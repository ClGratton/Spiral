#include "Engine/Assets/FabZipStaging.h"

#include "Engine/Core/Sha256.h"

#include <random>
#include <utility>
#include <vector>

namespace Engine
{
    namespace
    {
        constexpr std::string_view kUnsupported = "Fab package staging is not implemented on this platform";
        constexpr size_t kCopyChunkBytes = 256 * 1024;

        bool Fail(std::string& error, std::string message)
        {
            error = std::move(message);
            return false;
        }

        bool IsSingleSegmentName(std::string_view name)
        {
            if (name.empty() || name.size() > 255 || name == "." || name == "..")
                return false;
            for (const unsigned char character : name)
            {
                const bool allowed = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || character == '.' || character == '_' || character == '-';
                if (!allowed)
                    return false;
            }
            return true;
        }

        std::string RandomSuffix()
        {
            static constexpr char kDigits[] = "0123456789abcdef";
            std::random_device device;
            std::string suffix;
            for (int word = 0; word < 2; ++word)
            {
                const unsigned int value = device();
                for (int shift = 28; shift >= 0; shift -= 4)
                    suffix.push_back(kDigits[(value >> shift) & 0xf]);
            }
            return suffix;
        }

        bool IsCanonicalMemberPath(std::string_view path, std::vector<std::string>& segments)
        {
            segments.clear();
            if (path.empty() || path.size() > 4096)
                return false;
            size_t begin = 0;
            while (begin <= path.size())
            {
                const size_t end = path.find('/', begin);
                const std::string_view segment = path.substr(begin, end == std::string_view::npos ? end : end - begin);
                if (segment.empty() || segment == "." || segment == ".." || segment.size() > 255)
                    return false;
                for (const unsigned char character : segment)
                    if (character < 0x20 || character == 0x7f || character == '\\')
                        return false;
                segments.emplace_back(segment);
                if (end == std::string_view::npos)
                    break;
                begin = end + 1;
            }
            return !segments.empty();
        }
    }

    bool IsFabStagingSupported()
    {
        return HasNativeFileSupport();
    }

    bool PrepareFabStagingRoot(const std::filesystem::path& root, std::string& error)
    {
        if (!IsFabStagingSupported())
            return Fail(error, std::string(kUnsupported));
        std::error_code filesystemError;
        std::filesystem::path absolute = std::filesystem::absolute(root, filesystemError);
        if (filesystemError || root.empty())
            return Fail(error, "the staging root path is empty or cannot be made absolute");
        absolute = absolute.lexically_normal();
        if (!absolute.has_filename())
            absolute = absolute.parent_path();

        std::filesystem::path current = absolute.root_path();
        for (const std::filesystem::path& element : absolute.relative_path())
        {
            current /= element;
            if (!EnsureOwnerOnlyDirectoryPath(current))
                return Fail(error, "could not create a staging root component: " + NativeErrorText());
        }
        const NativeFile directory = OpenDirectoryPath(absolute, false, NativeShare::AllowRename);
        if (!directory.IsOpen() || !directory.IsOwnerOnlyDirectory())
            return Fail(error, "the staging root is not a real directory owned by this user with no access for other users");
        return true;
    }

    FabStagingDirectory::~FabStagingDirectory()
    {
        std::string ignored;
        Remove(ignored);
    }

    FabStagingDirectory::FabStagingDirectory(FabStagingDirectory&& other) noexcept
        : m_Path(std::move(other.m_Path))
        , m_Name(std::move(other.m_Name))
        , m_Parent(std::move(other.m_Parent))
        , m_Directory(std::move(other.m_Directory))
        , m_Identity(other.m_Identity)
    {
        other.Reset();
    }

    FabStagingDirectory& FabStagingDirectory::operator=(FabStagingDirectory&& other) noexcept
    {
        if (this != &other)
        {
            std::string ignored;
            Remove(ignored);
            m_Path = std::move(other.m_Path);
            m_Name = std::move(other.m_Name);
            m_Parent = std::move(other.m_Parent);
            m_Directory = std::move(other.m_Directory);
            m_Identity = other.m_Identity;
            other.Reset();
        }
        return *this;
    }

    void FabStagingDirectory::Reset() noexcept
    {
        m_Directory.Close();
        m_Parent.Close();
        m_Identity = {};
        m_Path.clear();
        m_Name.clear();
    }

    bool FabStagingDirectory::CreateIn(const NativeFile& parent, const std::filesystem::path& parentPath,
        const std::string& name, FabStagingDirectory& out, bool& nameTaken, std::string& error)
    {
        FabStagingDirectory created;
        created.m_Directory = CreateDirectoryAt(parent, name, NativeAccess::OwnerOnly, NativeShare::AllowRename);
        nameTaken = created.m_Directory.Error() == NativeFileError::Exists;
        if (!created.m_Directory.IsOpen())
            return Fail(error, nameTaken ? "staging entry already exists: " + name
                                         : "could not create a staging directory: " + NativeErrorText());
        NativeFileStatus status;
        created.m_Parent = parent.Duplicate();
        if (!created.m_Parent.IsOpen() || !created.m_Directory.GetStatus(status) || !created.m_Directory.IsOwnerOnlyDirectory())
        {
            if (created.m_Directory.GetStatus(status))
                (void)RemoveAt(parent, name, status.Identity);
            return Fail(error, "the new staging directory is not an owned directory");
        }
        created.m_Identity = status.Identity;
        created.m_Path = parentPath / name;
        created.m_Name = name;
        out = std::move(created);
        error.clear();
        return true;
    }

    bool FabStagingDirectory::Create(const std::filesystem::path& root, std::string_view prefix,
        FabStagingDirectory& out, std::string& error)
    {
        if (!IsFabStagingSupported())
            return Fail(error, std::string(kUnsupported));
        if (!IsSingleSegmentName(prefix))
            return Fail(error, "the staging directory prefix is not a single portable name");
        const NativeFile rootDirectory = OpenDirectoryPath(root, false, NativeShare::AllowRename);
        if (!rootDirectory.IsOpen() || !rootDirectory.IsOwnerOnlyDirectory())
            return Fail(error, "the staging root is not an owner-only directory");

        for (int attempt = 0; attempt < 8; ++attempt)
        {
            bool nameTaken = false;
            if (CreateIn(rootDirectory, root, std::string(prefix) + "-" + RandomSuffix(), out, nameTaken, error))
                return true;
            if (!nameTaken)
                return false;
        }
        return Fail(error, "could not choose an unused staging directory name");
    }

    bool FabStagingDirectory::CreateChild(std::string_view name, FabStagingDirectory& out, std::string& error) const
    {
        if (!IsValid() || !IsSingleSegmentName(name))
            return Fail(error, "the staging child name is invalid or the parent is not valid");
        bool nameTaken = false;
        return CreateIn(m_Directory, m_Path, std::string(name), out, nameTaken, error);
    }

    bool FabStagingDirectory::RemoveChild(std::string_view name, std::string& error) const
    {
        if (!IsValid() || !IsSingleSegmentName(name))
            return Fail(error, "the staging child name is invalid or the parent is not valid");
        return RemoveTreeAt(m_Directory, std::string(name), error);
    }

    bool FabStagingDirectory::Remove(std::string& error)
    {
        if (!IsValid())
            return true;
        NativeFileStatus status;
        const NativeFileError inspected = GetStatusAt(m_Parent, m_Name, status);
        if (inspected != NativeFileError::None && inspected != NativeFileError::NotFound)
            return Fail(error, "could not inspect the staging directory: " + NativeErrorText());
        if (inspected == NativeFileError::NotFound || !status.IsDirectory || status.Identity != m_Identity)
        {
            // Already gone, or the name now belongs to someone else; that is not ours to delete.
            Reset();
            return true;
        }
        if (!RemoveTreeContents(m_Directory, error))
            return false;
        const NativeFileError removed = RemoveAt(m_Parent, m_Name, m_Identity);
        if (removed != NativeFileError::None && removed != NativeFileError::NotFound)
            return Fail(error, "could not remove the staging directory: " + NativeErrorText());
        Reset();
        return true;
    }

    bool CopyRegularFileIntoStaging(const std::filesystem::path& source, const FabStagingDirectory& destination,
        std::string_view name, u64 maximumBytes, const std::function<bool()>& isCancelled,
        FabStagedCopy& out, std::string& error)
    {
        if (!destination.IsValid() || !IsSingleSegmentName(name))
            return Fail(error, "the staged copy name is invalid or the destination is not valid");
        const std::string leaf(name);

        const NativeFile input = OpenSourceFile(source);
        if (!input.IsOpen())
            return Fail(error, "could not open the source file: " + NativeErrorText());
        NativeFileStatus before;
        if (!input.GetStatus(before) || !before.IsRegularFile)
            return Fail(error, "the source is not a regular file");
        if (before.Size > maximumBytes)
            return Fail(error, "the source file is larger than the intake limit");

        NativeFile output = CreateFileAt(destination.m_Directory, leaf);
        if (!output.IsOpen())
            return Fail(error, "could not create the staged copy: " + NativeErrorText());
        NativeFileStatus created;
        if (!output.GetStatus(created))
            return Fail(error, "the staged copy cannot be inspected");
        const auto discard = [&](std::string message)
        {
            output.Close();
            (void)RemoveAt(destination.m_Directory, leaf, created.Identity);
            return Fail(error, std::move(message));
        };
        if (!created.IsRegularFile)
            return discard("the staged copy is not a regular file");

        Sha256Builder hash;
        std::vector<u8> buffer(kCopyChunkBytes);
        u64 total = 0;
        for (;;)
        {
            if (isCancelled && isCancelled())
                return discard("cancelled");
            const i64 count = input.Read(buffer);
            if (count < 0)
                return discard("could not read the source file: " + NativeErrorText());
            if (count == 0)
                break;
            total += static_cast<u64>(count);
            if (total > maximumBytes)
                return discard("the source file grew past the intake limit while it was copied");
            const std::span<const u8> bytes(buffer.data(), static_cast<size_t>(count));
            hash.Update(bytes);
            if (!output.WriteAll(bytes))
                return discard("could not write the staged copy: " + NativeErrorText());
        }
        NativeFileStatus after;
        if (!input.GetStatus(after) || before.Size != total || after.Size != total)
            return discard("the source file changed while it was copied");
        if (!output.Flush())
            return discard("could not flush the staged copy: " + NativeErrorText());
        out.Bytes = total;
        out.Sha256 = hash.FinalizeHex();
        error.clear();
        return true;
    }

    FabZipStagingSink::FabZipStagingSink(const FabStagingDirectory& destination, std::function<bool()> isCancelled)
        : m_IsCancelled(std::move(isCancelled))
    {
        if (destination.IsValid())
            m_Root = destination.m_Directory.Duplicate();
    }

    FabZipStagingSink::~FabZipStagingSink()
    {
        DiscardCurrent();
    }

    void FabZipStagingSink::DiscardCurrent() noexcept
    {
        if (m_File.IsOpen())
        {
            m_File.Close();
            (void)RemoveAt(m_Parent, m_Leaf, m_Identity);
        }
        m_Parent.Close();
        m_Leaf.clear();
        m_Identity = {};
        m_Declared = 0;
        m_Written = 0;
    }

    bool FabZipStagingSink::BeginFile(std::string_view relativePath, u64 size)
    {
        if (!m_Root.IsOpen() || m_File.IsOpen() || (m_IsCancelled && m_IsCancelled()))
            return false;
        std::vector<std::string> segments;
        if (!IsCanonicalMemberPath(relativePath, segments))
            return false;

        NativeFile directory = m_Root.Duplicate();
        for (size_t index = 0; directory.IsOpen() && index + 1 < segments.size(); ++index)
        {
            NativeFile next = CreateDirectoryAt(directory, segments[index], NativeAccess::OwnerOnly, NativeShare::AllowRename);
            if (next.Error() == NativeFileError::Exists)
                next = OpenDirectoryAt(directory, segments[index], NativeShare::AllowRename);
            if (!next.IsOpen() || !next.IsOwnerOnlyDirectory() || !HasExactName(next, segments[index]))
                return false;
            directory = std::move(next);
        }
        if (!directory.IsOpen())
            return false;

        NativeFile file = CreateFileAt(directory, segments.back());
        NativeFileStatus created;
        if (!file.IsOpen() || !file.GetStatus(created))
            return false;
        m_Identity = created.Identity;
        m_Leaf = segments.back();
        m_Parent = std::move(directory);
        m_File = std::move(file);
        m_Declared = size;
        m_Written = 0;
        if (created.IsRegularFile && created.LinkCount == 1)
            return true;
        DiscardCurrent();
        return false;
    }

    bool FabZipStagingSink::Write(std::span<const u8> bytes)
    {
        if (!m_File.IsOpen() || (m_IsCancelled && m_IsCancelled()) || bytes.size() > m_Declared - m_Written)
            return false;
        if (!m_File.WriteAll(bytes))
            return false;
        m_Written += bytes.size();
        return true;
    }

    bool FabZipStagingSink::EndFile()
    {
        if (!m_File.IsOpen() || m_Written != m_Declared || !m_File.Flush())
            return false;
        NativeFileStatus linked;
        if (GetStatusAt(m_Parent, m_Leaf, linked) != NativeFileError::None || !linked.IsRegularFile
            || linked.Identity != m_Identity || linked.LinkCount != 1 || linked.Size != m_Declared)
            return false;
        m_File.Close();
        m_Parent.Close();
        ++m_CommittedFiles;
        m_CommittedBytes += m_Declared;
        m_Leaf.clear();
        return true;
    }

    void FabZipStagingSink::AbortFile()
    {
        DiscardCurrent();
    }

    bool ExtractFabZipToStaging(const FabArchiveInput& input, const FabArchiveLimits& limits,
        const FabStagingDirectory& destination, const std::function<bool()>& isCancelled,
        u64* outFileCount, u64* outBytes, std::string& error)
    {
        if (!IsFabStagingSupported())
            return Fail(error, std::string(kUnsupported));
        if (!destination.IsValid())
            return Fail(error, "the extraction destination is not valid");
        FabZipStagingSink sink(destination, isCancelled);
        std::string extractError;
        if (!ExtractFabZip(input, limits, sink, extractError))
        {
            if (isCancelled && isCancelled())
                return Fail(error, "cancelled");
            return Fail(error, std::move(extractError));
        }
        if (outFileCount)
            *outFileCount = sink.CommittedFileCount();
        if (outBytes)
            *outBytes = sink.CommittedBytes();
        error.clear();
        return true;
    }
}
