#include "RecoveryCopy.h"

#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/FloatText.h"
#include "Engine/Core/PathText.h"
#include "Engine/Core/Sha256.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <Windows.h>
#else
    #include <cerrno>
    #include <fcntl.h>
    #include <sys/file.h>
    #include <unistd.h>
#endif

namespace
{
    namespace fs = std::filesystem;

    constexpr int kFormatVersion = 1;
    constexpr std::string_view kMagic = "SpiralRecovery";
    constexpr std::string_view kExtension = ".spiralrecovery";
    // Far above any real copy (a 10,000 entity scene is about 2 MB); it bounds what a damaged
    // or foreign file can make the Editor read.
    constexpr Engine::u64 kMaximumBytes = 1ull << 30;

    using Lock = std::shared_ptr<void>;

    // Takes the lock file. Empty when it cannot be taken; outHeld says that a running Editor
    // has it. The system releases it however the process ends.
    Lock TryLock(const fs::path& path, bool create, bool* outHeld = nullptr)
    {
        if (outHeld)
            *outHeld = false;
#if defined(_WIN32)
        const HANDLE handle = ::CreateFileW(path.c_str(), GENERIC_READ | DELETE, 0, nullptr,
            create ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle != INVALID_HANDLE_VALUE)
            return Lock(handle, [](void* held) { ::CloseHandle(held); });
        if (outHeld)
            *outHeld = ::GetLastError() == ERROR_SHARING_VIOLATION;
        return {};
#else
        const int file = ::open(path.c_str(), O_RDWR | O_CLOEXEC | (create ? O_CREAT : 0), 0600);
        if (file < 0)
            return {};
        if (::flock(file, LOCK_EX | LOCK_NB) != 0)
        {
            if (outHeld)
                *outHeld = errno == EWOULDBLOCK;
            ::close(file);
            return {};
        }
        return Lock(new int(file), [path](void* held)
        {
            std::error_code ignored;
            fs::remove(path, ignored);
            ::close(*static_cast<int*>(held));
            delete static_cast<int*>(held);
        });
#endif
    }

    bool IsSessionRunning(const fs::path& folder, const std::string& session)
    {
        // Taking the lock of an ended session removes its file.
        bool held = false;
        TryLock(folder / (session + ".lock"), false, &held);
        return held;
    }

    void AddPart(std::string& bytes, std::string_view name, const std::string& text)
    {
        bytes += "Part ";
        bytes += name;
        bytes += ' ' + std::to_string(text.size()) + '\n' + text;
    }

    double MillisecondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
}

namespace EditorRecovery
{
    bool RemoveFolderTree(const fs::path& folder, const std::stop_token& stop)
    {
        std::error_code error;
        for (fs::directory_iterator entry(folder, error), end; !error && entry != end && !stop.stop_requested();
             entry.increment(error))
        {
            std::error_code ignored;
            // A junction has its own type, so only a real directory is entered.
            if (entry->symlink_status(ignored).type() == fs::file_type::directory)
                RemoveFolderTree(entry->path(), stop);
            else
                fs::remove(entry->path(), ignored);
        }
        if (stop.stop_requested())
            return false;
        fs::remove(folder, error);
        return !fs::exists(fs::symlink_status(folder, error));
    }

    std::shared_ptr<void> NotePartialCopy(const fs::path& root, const fs::path& folder)
    {
        if (root.empty())
            return {};
        const fs::path notes = root / "PartialCopies";
        std::error_code error;
        fs::create_directories(notes, error);
        fs::path note = notes / folder.filename();
        note += ".partial";
        // Claimed before the note exists, so another Editor never sees it without an owner.
        const Lock lock = TryLock(fs::path(note).replace_extension(".lock"), true);
        std::string problem;
        if (!lock || !Engine::WriteFileAtomically(note, Engine::PathToUtf8(folder), problem))
            return {};
        // Not null, so that a caller can tell that the note exists.
        return std::shared_ptr<void>(lock.get(), [lock, note, folder](void*)
        {
            std::error_code ignored;
            if (!fs::exists(fs::symlink_status(folder, ignored)))
                fs::remove(note, ignored);
        });
    }

    void RemoveAbandonedCopies(const fs::path& root, const std::stop_token& stop)
    {
        if (root.empty())
            return;
        std::error_code error;
        std::vector<fs::path> notes;
        for (fs::directory_iterator entry(root / "PartialCopies", error), end; !error && entry != end; entry.increment(error))
            if (entry->path().extension() == ".partial")
                notes.push_back(entry->path());
        for (const fs::path& note : notes)
        {
            const Lock lock = TryLock(fs::path(note).replace_extension(".lock"), true);
            if (!lock || stop.stop_requested())
                continue;
            std::ifstream input(note, std::ios::binary);
            const std::string text { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
            input.close();
            const fs::path folder(std::u8string(text.begin(), text.end()));
            const std::string name = Engine::PathToUtf8(folder.filename());
            const size_t mark = name.rfind(".saving-");
            if (!folder.is_absolute() || !name.starts_with(".") || mark == std::string::npos || mark < 2
                || mark + 8 == name.size() || name.find_first_not_of("0123456789", mark + 8) != std::string::npos)
                continue;
            // A drive that is not there now keeps its note for a later start.
            const fs::file_status status = fs::symlink_status(folder, error);
            const bool gone = status.type() == fs::file_type::not_found && fs::is_directory(folder.parent_path(), error);
            if (gone || (status.type() == fs::file_type::directory && RemoveFolderTree(folder, stop)))
                fs::remove(note, error);
        }
    }

    bool Serialize(const Content& content, std::string& outBytes)
    {
        std::string manifest;
        std::string error;
        if (!Engine::SerializeProjectManifest(content.Manifest, manifest, error))
            return false;

        std::ostringstream header;
        header.imbue(Engine::TextLocale());
        header << "Project " << std::quoted(Engine::PathToUtf8(content.ProjectPath)) << '\n'
            << "Time " << content.UnixSeconds << '\n'
            << "Edits " << content.EditCount << ' ' << content.Edits.size() << '\n';
        for (const std::string& edit : content.Edits)
            header << std::quoted(edit) << '\n';
        std::string body = header.str();
        AddPart(body, "Manifest", manifest);

        if (content.State)
        {
            // Copied only for an edit in progress or moved paths; this is the writer thread.
            std::optional<EditorHistoryState> edited;
            if (content.EditedEntity || content.EditedMaterial || !content.MovedAssets.empty())
            {
                edited = *content.State;
                if (content.EditedEntity)
                {
                    if (Engine::SceneEntity* entity = edited->Scene.TryGetEntity(content.EditedEntity->EntityHandle))
                        *entity = *content.EditedEntity;
                    // Refreshes the camera values the Scene keeps beside the entity.
                    edited->Scene.SetMainCameraEntity(edited->Scene.GetMainCameraEntity());
                }
                if (content.EditedMaterial)
                {
                    edited->MaterialLibrary.Set(content.EditedMaterial->first, content.EditedMaterial->second);
                    edited->AssetRegistry.SetAssetName(content.EditedMaterial->first, content.EditedMaterial->second.Name);
                }
                for (const auto& [handle, path] : content.MovedAssets)
                    if (Engine::AssetMetadata* asset = edited->AssetRegistry.GetAsset(handle))
                        asset->SourcePath = path;
            }
            const EditorHistoryState& state = edited ? *edited : *content.State;
            std::string text;
            if (!state.AssetRegistry.WriteText(text, content.ProjectPath))
                return false;
            AddPart(body, "Registry", text);
            for (const Engine::AssetMetadata& asset : state.AssetRegistry.GetAssets())
            {
                const Engine::MaterialAsset* material = asset.Type == Engine::AssetType::Material
                        && asset.SourcePolicy == Engine::AssetSourcePolicy::PhysicalFile
                    ? state.MaterialLibrary.Get(asset.Handle) : nullptr;
                if (!material)
                    continue;
                if (!material->WriteText(text))
                    return false;
                AddPart(body, "Material:" + std::to_string(asset.Handle), text);
            }
            if (!state.Scene.WriteText(text, content.ProjectPath))
                return false;
            AddPart(body, "Scene", text);
        }

        outBytes = std::string(kMagic) + ' ' + std::to_string(kFormatVersion) + "\nChecksum "
            + Engine::Sha256Builder::HashString(body) + '\n' + body;
        return true;
    }

    ReadStatus Deserialize(std::string_view bytes, Copy& outCopy)
    {
        std::istringstream input { std::string(bytes) };
        input.imbue(Engine::TextLocale());
        std::string word;
        int version = 0;
        if (!(input >> word >> version) || word != kMagic || version < 1)
            return ReadStatus::Damaged;
        if (version > kFormatVersion)
            return ReadStatus::Newer;
        std::string checksum;
        if (!(input >> word >> checksum) || word != "Checksum" || input.get() != '\n')
            return ReadStatus::Damaged;
        if (Engine::Sha256Builder::HashString(bytes.substr(static_cast<size_t>(input.tellg()))) != checksum)
            return ReadStatus::Damaged;

        Copy copy;
        std::string project;
        size_t names = 0;
        if (!(input >> word >> std::quoted(project)) || word != "Project" || !(input >> word >> copy.UnixSeconds)
            || word != "Time" || !(input >> word >> copy.EditCount >> names) || word != "Edits" || names > 64)
            return ReadStatus::Damaged;
        copy.ProjectPath = fs::path(std::u8string(project.begin(), project.end()));
        copy.Edits.resize(names);
        for (std::string& edit : copy.Edits)
            if (!(input >> std::quoted(edit)))
                return ReadStatus::Damaged;

        bool hasManifest = false;
        bool hasRegistry = false;
        std::string name;
        size_t size = 0;
        while (input >> word >> name >> size)
        {
            if (word != "Part" || input.get() != '\n')
                return ReadStatus::Damaged;
            const size_t start = static_cast<size_t>(input.tellg());
            if (size > bytes.size() - start)
                return ReadStatus::Damaged;
            std::string text(bytes.substr(start, size));
            input.seekg(static_cast<std::streamoff>(start + size));
            std::istringstream part(text);
            std::string error;
            bool read = false;
            if (name == "Manifest")
                read = hasManifest = Engine::DeserializeProjectManifest(text, copy.Manifest, error);
            else if (name == "Registry")
                read = hasRegistry = hasManifest && copy.Registry.ReadText(part,
                    copy.ProjectPath.parent_path() / fs::path(copy.Manifest.AssetRegistryPath));
            else if (name == "Scene")
                read = copy.HasScene = Engine::Scene::ReadText(part, copy.ProjectPath, copy.Scene);
            else if (name.starts_with("Material:"))
            {
                Engine::MaterialAsset material;
                read = Engine::MaterialAsset::ReadText(part, material);
                copy.Materials.emplace_back(std::strtoull(name.c_str() + 9, nullptr, 10), std::move(material));
            }
            if (!read)
                return ReadStatus::Damaged;
        }
        if (!hasManifest || copy.HasScene != hasRegistry)
            return ReadStatus::Damaged;
        copy.EntityCount = copy.Scene.GetEntities().size();
        outCopy = std::move(copy);
        return ReadStatus::Ok;
    }

    Store::~Store()
    {
        {
            const std::lock_guard lock(m_Mutex);
            m_Stop = true;
        }
        m_Changed.notify_all();
        if (m_Thread.joinable())
            m_Thread.join();
    }

    fs::path Store::Folder(const fs::path& projectPath) const
    {
        return m_Root / Engine::Sha256Builder::HashString(Engine::PathToUtf8(projectPath)).substr(0, 16);
    }

    FindResult Store::Find(const fs::path& projectPath) const
    {
        FindResult result;
        if (!Enabled())
            return result;
        const fs::path folder = Folder(projectPath);
        std::error_code error;
        std::vector<fs::path> files;
        for (fs::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
            files.push_back(entry->path());

        for (const fs::path& file : files)
        {
            const std::string leaf = Engine::PathToUtf8(file.filename());
            // A write that was cut short: ".<session>.spiralrecovery.tmp.<n>".
            const size_t cut = leaf.find(std::string(kExtension) + ".tmp.");
            if (leaf.front() == '.' && cut != std::string::npos)
            {
                if (!IsSessionRunning(folder, leaf.substr(1, cut - 1)))
                    fs::remove(file, error);
                continue;
            }
            if (file.extension() != kExtension || IsSessionRunning(folder, Engine::PathToUtf8(file.stem())))
                continue;

            const auto note = [&](const char* reason)
            {
                result.Notes.push_back("A recovery copy was left alone because " + std::string(reason) + ": "
                    + Engine::PathToUtf8(file));
            };
            std::error_code sizeError;
            const Engine::u64 size = fs::file_size(file, sizeError);
            std::ifstream input(file, std::ios::binary);
            if (sizeError || !input || size > kMaximumBytes)
            {
                note("it could not be read");
                continue;
            }
            std::string bytes(static_cast<size_t>(size), '\0');
            input.read(bytes.data(), static_cast<std::streamsize>(size));
            Copy copy;
            const ReadStatus status = input.gcount() == static_cast<std::streamsize>(size)
                ? Deserialize(bytes, copy) : ReadStatus::Damaged;
            if (status == ReadStatus::Newer)
                note("a newer version of Spiral made it");
            else if (status == ReadStatus::Damaged)
                note("it is damaged");
            else if (copy.ProjectPath != projectPath)
                note("it belongs to another project");
            else
            {
                copy.File = file;
                result.Copies.push_back(std::move(copy));
            }
        }
        std::sort(result.Copies.begin(), result.Copies.end(),
            [](const Copy& left, const Copy& right) { return left.UnixSeconds > right.UnixSeconds; });
        return result;
    }

    void Store::Write(Content content)
    {
        {
            const std::lock_guard lock(m_Mutex);
            m_Pending = std::move(content);
            m_RemoveRequested = false;
        }
        if (!m_Thread.joinable())
            m_Thread = std::thread([this] { Run(); });
        m_Changed.notify_all();
    }

    void Store::Remove()
    {
        {
            const std::lock_guard lock(m_Mutex);
            m_Pending.reset();
            m_Result.reset();
            m_RemoveRequested = true;
        }
        m_Changed.notify_all();
    }

    void Store::Finish()
    {
        if (!m_Thread.joinable())
            return;
        std::unique_lock lock(m_Mutex);
        m_Changed.wait(lock, [this] { return !m_Pending && !m_RemoveRequested && !m_Working; });
    }

    bool Store::Busy() const
    {
        const std::lock_guard lock(m_Mutex);
        return m_Pending || m_Working;
    }

    std::optional<WriteResult> Store::TakeResult()
    {
        const std::lock_guard lock(m_Mutex);
        return std::exchange(m_Result, std::nullopt);
    }

    void Store::Run()
    {
        std::unique_lock lock(m_Mutex);
        while (true)
        {
            m_Changed.wait(lock, [this] { return m_Pending || m_RemoveRequested || m_Stop; });
            if (!m_Pending && !m_RemoveRequested)
                break;
            std::optional<Content> content = std::exchange(m_Pending, std::nullopt);
            m_RemoveRequested = false;
            m_Working = true;
            lock.unlock();
            std::optional<WriteResult> result;
            if (content)
                result = WriteNow(*content);
            else
                RemoveNow();
            // The snapshot can be the last one of its kind: free it here, not on the main thread.
            content.reset();
            lock.lock();
            m_Working = false;
            // A removal that arrived meanwhile makes this result meaningless.
            if (result && !m_RemoveRequested)
                m_Result = std::move(result);
            m_Changed.notify_all();
        }
    }

    WriteResult Store::WriteNow(const Content& content)
    {
        WriteResult result;
        const auto started = std::chrono::steady_clock::now();
        std::string bytes;
        if (!Serialize(content, bytes))
        {
            result.Error = "the project state could not be written as text";
            return result;
        }
        result.Bytes = bytes.size();
        // Without the time, so that identical work is recognized.
        const std::string checksum = Engine::Sha256Builder::HashString(
            std::string_view(bytes).substr(bytes.find("\nEdits ")));
        result.SerializeMilliseconds = MillisecondsSince(started);

        const fs::path folder = Folder(content.ProjectPath);
        if (m_Session.empty())
        {
            m_Session = std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "-"
                + Engine::Sha256Builder::HashString(std::to_string(reinterpret_cast<std::uintptr_t>(this))
                    + "-" + std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id()))).substr(0, 8);
        }
        const fs::path file = folder / (m_Session + std::string(kExtension));
        std::error_code error;
        if (m_File == file && m_Checksum == checksum && fs::exists(file, error))
        {
            result.Unchanged = true;
            return result;
        }

        const auto diskStarted = std::chrono::steady_clock::now();
        fs::create_directories(folder, error);
        const Lock previousLock = m_File.parent_path() == folder ? m_Lock : Lock();
        // Locked before the copy exists, so another Editor never sees a copy without an owner.
        const Lock held = previousLock ? previousLock : TryLock(folder / (m_Session + ".lock"), true);
        if (!held)
        {
            result.Error = "the recovery folder " + Engine::PathToUtf8(folder) + " cannot be written";
            return result;
        }
        if (!Engine::WriteFileAtomically(file, bytes, result.Error))
        {
            result.Error += " (" + Engine::PathToUtf8(file) + ")";
            return result;
        }
        // The project moved (Save As, New Project): the copy under the old name is replaced now.
        if (!m_File.empty() && m_File != file)
            fs::remove(m_File, error);
        m_Lock = held;
        m_File = file;
        m_Checksum = checksum;
        result.DiskMilliseconds = MillisecondsSince(diskStarted);
        return result;
    }

    void Store::RemoveNow()
    {
        std::error_code error;
        if (!m_File.empty())
            fs::remove(m_File, error);
        // A copy that could not be removed keeps its owner, and the next removal tries again.
        if (error)
            return;
        m_File.clear();
        m_Checksum.clear();
        m_Lock.reset();
    }
}
