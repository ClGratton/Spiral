#pragma once

#include "EditorHistoryState.h"

#include "Engine/Assets/ProjectManifest.h"

#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// The recovery copy of unsaved work: one file per running Editor, kept outside the
// project, written by its own thread and offered when the project opens after an abrupt
// end. Engine headers only, so EngineTests drives it without an Editor.
namespace EditorRecovery
{
    // Everything Save would write. The main thread fills it with a shared snapshot and a
    // few small values; the writer thread does the rest.
    struct Content
    {
        std::filesystem::path ProjectPath;
        Engine::ProjectManifest Manifest;
        // Empty when only project settings differ from the saved project.
        std::shared_ptr<const EditorHistoryState> State;
        // An edit still in progress, on top of State.
        std::optional<Engine::SceneEntity> EditedEntity;
        std::optional<std::pair<Engine::AssetHandle, Engine::MaterialAsset>> EditedMaterial;
        // Asset paths that changed since State was recorded (Save As).
        std::vector<std::pair<Engine::AssetHandle, std::string>> MovedAssets;
        // The names of the unsaved edits, newest first, and how many there are in all.
        std::vector<std::string> Edits;
        Engine::u64 EditCount = 0;
        Engine::i64 UnixSeconds = 0;
    };

    struct Copy
    {
        std::filesystem::path File;
        std::filesystem::path ProjectPath;
        Engine::i64 UnixSeconds = 0;
        std::vector<std::string> Edits;
        Engine::u64 EditCount = 0;
        size_t EntityCount = 0;
        bool HasScene = false;
        Engine::ProjectManifest Manifest;
        Engine::Scene Scene;
        Engine::AssetRegistry Registry;
        std::vector<std::pair<Engine::AssetHandle, Engine::MaterialAsset>> Materials;
    };

    enum class ReadStatus { Ok, Damaged, Newer };

    // A Save As fills a hidden folder beside the destination, which an Editor that is killed
    // leaves behind. It is written down here first, under root. The result keeps it claimed as
    // this Editor's while it lives and, when destroyed, forgets it if the folder is gone.
    std::shared_ptr<void> NotePartialCopy(const std::filesystem::path& root, const std::filesystem::path& folder);
    // What may be deleted, and nothing else: a folder that is (1) written down under root,
    // (2) not claimed by a running Editor, (3) named ".<name>.saving-<digits>" and (4) a real
    // directory, not a link. Links inside it are removed as links and never followed.
    void RemoveAbandonedCopies(const std::filesystem::path& root, const std::stop_token& stop);
    // Removes a directory without following links. False when something is left.
    bool RemoveFolderTree(const std::filesystem::path& folder, const std::stop_token& stop);

    bool Serialize(const Content& content, std::string& outBytes);
    ReadStatus Deserialize(std::string_view bytes, Copy& outCopy);

    struct WriteResult
    {
        std::string Error;
        size_t Bytes = 0;
        double SerializeMilliseconds = 0.0;
        double DiskMilliseconds = 0.0;
        // The copy on disk already held exactly this.
        bool Unchanged = false;
    };

    struct FindResult
    {
        // Newest first.
        std::vector<Copy> Copies;
        // Copies that cannot be offered, with the reason. They stay where they are.
        std::vector<std::string> Notes;
    };

    class Store
    {
    public:
        Store() = default;
        ~Store();
        Store(const Store&) = delete;
        Store& operator=(const Store&) = delete;

        // An empty root turns recovery off.
        void SetRoot(std::filesystem::path root) { m_Root = std::move(root); }
        bool Enabled() const { return !m_Root.empty(); }
        const std::filesystem::path& Root() const { return m_Root; }

        // The copies an ended Editor left for this project. A copy whose Editor still runs
        // is skipped, and leftovers of a write that was cut short are removed.
        FindResult Find(const std::filesystem::path& projectPath) const;

        // Hands the content to the writer thread and returns. The previous copy stays until
        // the new one is complete on disk.
        void Write(Content content);
        // Removes this Editor's copy, after a write that is still running.
        void Remove();
        // Waits for the writer thread to finish what it was given.
        void Finish();
        bool Busy() const;
        std::optional<WriteResult> TakeResult();

    private:
        void Run();
        WriteResult WriteNow(const Content& content);
        void RemoveNow();
        std::filesystem::path Folder(const std::filesystem::path& projectPath) const;

    private:
        std::filesystem::path m_Root;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Changed;
        std::thread m_Thread;
        std::optional<Content> m_Pending;
        std::optional<WriteResult> m_Result;
        bool m_RemoveRequested = false;
        bool m_Working = false;
        bool m_Stop = false;
        // Writer thread only.
        std::string m_Session;
        std::filesystem::path m_File;
        std::string m_Checksum;
        // The open lock file that tells other Editors this one is running.
        std::shared_ptr<void> m_Lock;
    };
}
