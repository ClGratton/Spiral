#include "Engine/Assets/ProjectCommit.h"

#include "Engine/Assets/NativeFile.h"
#include "Engine/Assets/ProjectManifest.h"
#include "Engine/Core/AtomicFile.h"
#include "Engine/Core/PathText.h"
#include "Engine/Core/Sha256.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <span>
#include <system_error>
#include <utility>

namespace Engine
{
    namespace
    {
        bool IsLowerSha256Hex(std::string_view text)
        {
            return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char character)
            {
                return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
            });
        }

        std::string AsciiLower(std::string text)
        {
            for (char& character : text)
                if (character >= 'A' && character <= 'Z')
                    character = static_cast<char>(character - 'A' + 'a');
            return text;
        }

        constexpr size_t kHashChunkBytes = 1u << 20;
    }

    namespace
    {
        enum class VerifyStatus
        {
            Verified,
            Mismatch,
            Cancelled
        };

        VerifyStatus VerifyGenerationDirectoryImpl(const std::filesystem::path& directory,
            const std::vector<ProjectCommitArtifact>& artifacts, bool hashContents,
            const std::function<bool()>& isCancelled, std::string& outError)
        {
            const auto mismatch = [&outError](std::string message)
            {
                outError = std::move(message);
                return VerifyStatus::Mismatch;
            };

            std::map<std::string, std::string> expectedFiles;
            std::set<std::string> expectedDirectories;
            std::set<std::string> foldedNames;
            for (const ProjectCommitArtifact& artifact : artifacts)
            {
                if (!IsPortableProjectRelativePath(artifact.RelativePath) || !IsLowerSha256Hex(artifact.Sha256)
                    || !foldedNames.insert(AsciiLower(artifact.RelativePath)).second)
                    return mismatch("the generation artifact list is malformed or has duplicate names");
                expectedFiles.emplace(artifact.RelativePath, artifact.Sha256);
                for (size_t slash = artifact.RelativePath.find('/'); slash != std::string::npos;
                    slash = artifact.RelativePath.find('/', slash + 1))
                    expectedDirectories.insert(artifact.RelativePath.substr(0, slash));
            }

            std::error_code filesystemError;
            const std::filesystem::file_status rootStatus
                = std::filesystem::symlink_status(directory, filesystemError);
            if (filesystemError || !std::filesystem::is_directory(rootStatus))
                return mismatch("the generation directory is missing or is not a real directory");

            std::set<std::string> found;
            std::vector<std::pair<std::filesystem::path, std::string>> pending { { directory, std::string() } };
            while (!pending.empty())
            {
                const auto [path, prefix] = pending.back();
                pending.pop_back();
                std::filesystem::directory_iterator entry(path, filesystemError);
                for (const std::filesystem::directory_iterator end; !filesystemError && entry != end;
                    entry.increment(filesystemError))
                {
                    const std::string relative = prefix + PathToUtf8(entry->path().filename());
                    const std::filesystem::file_status status = entry->symlink_status(filesystemError);
                    if (filesystemError)
                        return mismatch("could not inspect a generation entry");
                    if (std::filesystem::is_directory(status) && expectedDirectories.contains(relative))
                        pending.emplace_back(entry->path(), relative + "/");
                    else if (std::filesystem::is_regular_file(status) && expectedFiles.contains(relative))
                        found.insert(relative);
                    else
                        return mismatch("the generation holds an unexpected entry: " + relative);
                }
                if (filesystemError)
                    return mismatch("could not enumerate the generation directory");
            }
            for (const auto& [relative, expectedHash] : expectedFiles)
            {
                (void)expectedHash;
                if (!found.contains(relative))
                    return mismatch("the generation is missing an artifact: " + relative);
            }

            if (!hashContents)
                return VerifyStatus::Verified;

            const auto cancelled = [&outError]()
            {
                outError = "generation verification was cancelled";
                return VerifyStatus::Cancelled;
            };
            std::vector<char> buffer(kHashChunkBytes);
            for (const auto& [relative, expectedHash] : expectedFiles)
            {
                if (isCancelled && isCancelled())
                    return cancelled();
                std::ifstream input(directory / std::filesystem::path(relative), std::ios::in | std::ios::binary);
                if (!input)
                    return mismatch("could not open a generation artifact: " + relative);
                Sha256Builder hash;
                while (input.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || input.gcount() > 0)
                {
                    hash.Update(std::span<const u8>(
                        reinterpret_cast<const u8*>(buffer.data()), static_cast<size_t>(input.gcount())));
                    if (isCancelled && isCancelled())
                        return cancelled();
                }
                if (input.bad() || hash.FinalizeHex() != expectedHash)
                    return mismatch("a generation artifact does not match its recorded SHA-256: " + relative);
            }
            return VerifyStatus::Verified;
        }
    }

    bool VerifyGenerationDirectory(const std::filesystem::path& directory,
        const std::vector<ProjectCommitArtifact>& artifacts, bool hashContents,
        const std::function<bool()>& isCancelled, std::string& outError)
    {
        return VerifyGenerationDirectoryImpl(directory, artifacts, hashContents, isCancelled, outError)
            == VerifyStatus::Verified;
    }

    namespace
    {
        std::vector<std::string> SplitSegments(std::string_view path)
        {
            std::vector<std::string> segments;
            size_t start = 0;
            while (start <= path.size())
            {
                const size_t separator = path.find('/', start);
                const size_t end = separator == std::string_view::npos ? path.size() : separator;
                segments.emplace_back(path.substr(start, end - start));
                if (separator == std::string_view::npos)
                    break;
                start = separator + 1;
            }
            return segments;
        }

        bool IsUnder(std::string_view path, std::string_view directory)
        {
            return path.size() > directory.size() && path.starts_with(directory)
                && path[directory.size()] == '/';
        }

        struct CreatedEntry
        {
            std::vector<std::string> Parents;  // directory chain from the project root
            std::string Name;
            NativeFileIdentity Identity;
        };

        // Opens a directory chain beneath `root` one component at a time without
        // following links. With `created` (and create=true) missing directories
        // are made and recorded so a failed transaction can remove them again.
        // The result is pinned: on Windows no directory of the chain can be
        // renamed or replaced while it is open.
        NativeFile OpenChain(const NativeFile& root, const std::vector<std::string>& segments, size_t count,
            bool create, std::vector<CreatedEntry>* created)
        {
            NativeFile current = root.Duplicate();
            for (size_t index = 0; index < count && current.IsOpen(); ++index)
            {
                const std::string& name = segments[index];
                NativeFile next = OpenDirectoryAt(current, name, NativeShare::Pinned);
                if (next.Error() == NativeFileError::NotFound && create)
                {
                    next = CreateDirectoryAt(current, name, NativeAccess::Inherited, NativeShare::Pinned);
                    if (next.Error() == NativeFileError::Exists)
                        next = OpenDirectoryAt(current, name, NativeShare::Pinned);
                    else if (next.IsOpen())
                    {
                        // The new directory's own entry lives in its parent: syncing both orders the
                        // whole created chain before the manifest rename that makes it reachable.
                        // A filesystem that journals directories independently (btrfs, f2fs) could
                        // otherwise lose "fab/" while keeping a manifest that names it. NTFS keeps
                        // one ordered metadata log, so there the later flushes cover the chain.
                        (void)next.Flush();
                        (void)current.Flush();
                        NativeFileStatus made;
                        if (created && next.GetStatus(made))
                            created->push_back({ { segments.begin(), segments.begin() + static_cast<std::ptrdiff_t>(index) },
                                name, made.Identity });
                    }
                }
                current = std::move(next);
            }
            return current;
        }

        std::span<const u8> AsBytes(std::string_view text)
        {
            return { reinterpret_cast<const u8*>(text.data()), text.size() };
        }

        ProjectCommitError ChainError(NativeFileError error)
        {
            return error == NativeFileError::NotReal ? ProjectCommitError::PathEscape : ProjectCommitError::IoFailure;
        }

        class CommitTransaction
        {
        public:
            explicit CommitTransaction(const ProjectCommitRequest& request)
                : m_Request(request) {}

            ProjectCommitResult Run()
            {
                if (!ValidateRequest())
                    return m_Result;

                m_Root = OpenDirectoryPath(m_Request.ProjectRoot, true, NativeShare::Pinned);
                if (!m_Root.IsOpen())
                    return Abort(ProjectCommitError::IoFailure, "could not open the project root");
                if (!Step(ProjectCommitHook::Begin, {}))
                    return Abort();
                if (!TryLockDirectory(m_Root, m_Lock))
                    return m_Lock.Error() == NativeFileError::Other
                        ? Abort(ProjectCommitError::IoFailure, "could not create the project lock file in the project folder")
                        : Abort(ProjectCommitError::LockUnavailable, "another project commit holds the project lock");
                if (!Step(ProjectCommitHook::Locked, {}) || !VerifyBase()
                    || !Step(ProjectCommitHook::BaseVerified, {}))
                    return Abort();

                if (m_Request.Generation && !PublishGeneration())
                    return Abort();

                for (const ProjectCommitFile& file : m_Request.RevisionFiles)
                    if (!WriteRevisionFile(file))
                        return Abort();

                if (!CheckPointerTargets() || !Step(ProjectCommitHook::BeforePointer, {})
                    || !CheckNotCancelled())
                    return Abort();

                if (!HoldManifestDirectory())
                    return Abort();
                bool directoryDurable = false;
                std::string writeError;
                if (!WriteFileAtomically(m_Request.ProjectRoot / std::filesystem::path(m_Request.ManifestRelativePath),
                        m_Request.ManifestBytes, writeError, &directoryDurable))
                    return Abort(ProjectCommitError::IoFailure,
                        "could not atomically replace the project manifest: " + writeError);

                // Irrevocable from here. Nothing below may report a rollback.
                m_Result.Outcome = directoryDurable ? ProjectCommitOutcome::Committed
                                                    : ProjectCommitOutcome::CommittedDurabilityUnconfirmed;
                m_Result.Error = ProjectCommitError::None;
                m_Result.Message.clear();
                m_Result.CommittedManifestSha256 = Sha256Builder::HashString(m_Request.ManifestBytes);
                m_Result.UndoBarrier = { true, m_PreviousRevision, m_NewManifest.ProjectRevision };

                if (m_Request.TestHook
                    && m_Request.TestHook(ProjectCommitHook::AfterPointer, {})
                        == ProjectCommitHookAction::SimulateCrash)
                    return m_Result;

                std::string reloadError;
                if (m_Request.ValidateCommitted && !m_Request.ValidateCommitted(reloadError))
                {
                    m_Result.Outcome = ProjectCommitOutcome::CommittedRecoveryRequired;
                    m_Result.Error = ProjectCommitError::ReloadValidationFailed;
                    m_Result.Message = "the committed project failed reload validation: " + reloadError;
                }
                return m_Result;
            }

        private:
            ProjectCommitResult Abort(ProjectCommitError error = ProjectCommitError::None,
                std::string message = {})
            {
                if (error != ProjectCommitError::None)
                    Record(error, std::move(message));
                m_ManifestHold.Close();
                if (!m_Crashed)
                    RemoveCreatedEntries();
                m_Result.Outcome = m_Result.Error == ProjectCommitError::Cancelled
                    ? ProjectCommitOutcome::Cancelled : ProjectCommitOutcome::NotCommitted;
                return m_Result;
            }

            bool Record(ProjectCommitError error, std::string message)
            {
                if (m_Result.Error == ProjectCommitError::None)
                {
                    m_Result.Error = error;
                    m_Result.Message = std::move(message);
                }
                return false;
            }

            bool Step(ProjectCommitHook point, std::string_view detail)
            {
                if (!m_Request.TestHook)
                    return true;
                switch (m_Request.TestHook(point, detail))
                {
                    case ProjectCommitHookAction::Continue:
                        return true;
                    case ProjectCommitHookAction::Cancel:
                        return Record(ProjectCommitError::Cancelled, "the commit was cancelled");
                    case ProjectCommitHookAction::Fail:
                        return Record(ProjectCommitError::InjectedFailure, "injected failure");
                    case ProjectCommitHookAction::SimulateCrash:
                        m_Crashed = true;
                        return Record(ProjectCommitError::InjectedFailure, "simulated crash");
                }
                return true;
            }

            bool CheckNotCancelled()
            {
                if (m_Request.IsCancelled && m_Request.IsCancelled())
                    return Record(ProjectCommitError::Cancelled, "the commit was cancelled");
                return true;
            }

            bool ValidateRequest()
            {
                const auto invalid = [this](ProjectCommitError error, std::string message)
                {
                    Record(error, std::move(message));
                    return false;
                };

                std::error_code filesystemError;
                if (m_Request.ProjectRoot.empty()
                    || !std::filesystem::is_directory(m_Request.ProjectRoot, filesystemError))
                    return invalid(ProjectCommitError::InvalidRequest, "the project root is not a directory");
                if (!IsPortableProjectRelativePath(m_Request.ManifestRelativePath))
                    return invalid(ProjectCommitError::PathEscape, "the manifest path is not a portable project-relative path");
                std::string parseError;
                if (!DeserializeProjectManifest(m_Request.ManifestBytes, m_NewManifest, parseError))
                    return invalid(ProjectCommitError::InvalidManifest, "the candidate manifest is invalid: " + parseError);
                if (!m_Request.ExpectedManifestSha256.empty() && !IsLowerSha256Hex(m_Request.ExpectedManifestSha256))
                    return invalid(ProjectCommitError::InvalidRequest, "the expected manifest hash is malformed");

                std::set<std::string> names { AsciiLower(m_Request.ManifestRelativePath) };
                std::string generationRoot;
                if (m_Request.Generation)
                {
                    const ProjectCommitGeneration& generation = *m_Request.Generation;
                    if (!IsPortableProjectRelativePath(generation.RelativeRoot))
                        return invalid(ProjectCommitError::PathEscape, "the generation root is not a portable project-relative path");
                    if (generation.Artifacts.empty())
                        return invalid(ProjectCommitError::InvalidRequest, "the generation lists no artifacts");
                    for (const ProjectCommitArtifact& artifact : generation.Artifacts)
                        if (!IsPortableProjectRelativePath(artifact.RelativePath) || !IsLowerSha256Hex(artifact.Sha256))
                            return invalid(ProjectCommitError::InvalidRequest, "a generation artifact entry is malformed");
                    generationRoot = AsciiLower(generation.RelativeRoot);
                    if (!names.insert(generationRoot).second || IsUnder(AsciiLower(m_Request.ManifestRelativePath), generationRoot))
                        return invalid(ProjectCommitError::InvalidRequest, "the manifest lies inside the generation");
                }
                for (const ProjectCommitFile& file : m_Request.RevisionFiles)
                {
                    if (!IsPortableProjectRelativePath(file.RelativePath))
                        return invalid(ProjectCommitError::PathEscape, "a revision file path is not a portable project-relative path");
                    const std::string folded = AsciiLower(file.RelativePath);
                    if (!names.insert(folded).second
                        || (!generationRoot.empty() && IsUnder(folded, generationRoot)))
                        return invalid(ProjectCommitError::InvalidRequest, "revision file paths collide with each other, the manifest, or the generation");
                }
                m_ManifestSegments = SplitSegments(m_Request.ManifestRelativePath);
                return true;
            }

            // The generation move and the manifest replacement resolve their directory by path. Windows
            // turns an empty directory into a junction even while it is pinned, so an entry held inside
            // keeps it real until the move is done. The project root already holds the project lock.
            bool HoldRealDirectory(const NativeFile& directory, const std::vector<std::string>& segments, NativeFile& hold)
            {
#if defined(GE_PLATFORM_WINDOWS)
                return segments.size() == 1 || TryLockDirectory(directory, hold)
                    || Record(ProjectCommitError::PathEscape, "a project directory was replaced or cannot be written during the commit");
#else
                (void)directory;
                (void)segments;
                (void)hold;
                return true;
#endif
            }

            bool HoldManifestDirectory()
            {
#if defined(GE_PLATFORM_WINDOWS)
                m_ManifestParent = OpenChain(m_Root, m_ManifestSegments, m_ManifestSegments.size() - 1, true, &m_Created);
                if (!m_ManifestParent.IsOpen())
                    return Record(ChainError(m_ManifestParent.Error()), "the manifest directory is not a real directory chain");
#endif
                return HoldRealDirectory(m_ManifestParent, m_ManifestSegments, m_ManifestHold);
            }

            bool VerifyBase()
            {
                // Kept open so the directory cannot be swapped before the manifest is replaced (Windows).
                m_ManifestParent = OpenChain(m_Root, m_ManifestSegments, m_ManifestSegments.size() - 1, false, nullptr);
                std::string current;
                bool exists = false;
                if (m_ManifestParent.IsOpen())
                {
                    const NativeFile file = OpenFileAt(m_ManifestParent, m_ManifestSegments.back());
                    if (file.IsOpen())
                    {
                        NativeFileStatus status;
                        if (!file.GetStatus(status) || !status.IsRegularFile || status.Size > kMaximumProjectManifestBytes)
                            return Record(ProjectCommitError::InvalidManifest, "the current manifest is not a bounded regular file");
                        current.resize(static_cast<size_t>(status.Size));
                        size_t offset = 0;
                        while (offset < current.size())
                        {
                            const i64 count = file.Read({ reinterpret_cast<u8*>(current.data()) + offset, current.size() - offset });
                            if (count <= 0)
                                return Record(ProjectCommitError::IoFailure, "could not read the current manifest");
                            offset += static_cast<size_t>(count);
                        }
                        exists = true;
                    }
                    else if (file.Error() == NativeFileError::NotReal)
                        return Record(ProjectCommitError::PathEscape, "the manifest is a symbolic link");
                    else if (file.Error() != NativeFileError::NotFound)
                        return Record(ProjectCommitError::IoFailure, "could not open the current manifest");
                }
                else if (m_ManifestParent.Error() == NativeFileError::NotReal)
                    return Record(ProjectCommitError::PathEscape, "the manifest path crosses a link or a non-directory");
                else if (m_ManifestParent.Error() != NativeFileError::NotFound)
                    return Record(ProjectCommitError::IoFailure, "could not open the manifest directory");

                const std::string currentHash = exists ? Sha256Builder::HashString(current) : std::string();
                if (currentHash != m_Request.ExpectedManifestSha256)
                    return Record(ProjectCommitError::BaseChanged,
                        "the project manifest changed since the candidate was built");

                m_PreviousRevision = 0;
                if (exists)
                {
                    ProjectManifest base;
                    std::string parseError;
                    if (!DeserializeProjectManifest(current, base, parseError))
                        return Record(ProjectCommitError::InvalidManifest,
                            "the current project manifest is unparsable and is not repaired: " + parseError);
                    m_PreviousRevision = base.ProjectRevision;
                }
                if (m_NewManifest.ProjectRevision != m_PreviousRevision + 1)
                    return Record(ProjectCommitError::InvalidManifest,
                        "the candidate ProjectRevision must be exactly one greater than the current revision");
                return true;
            }

            bool PublishGeneration()
            {
                const ProjectCommitGeneration& generation = *m_Request.Generation;
                const std::vector<std::string> segments = SplitSegments(generation.RelativeRoot);
                const NativeFile parent = OpenChain(m_Root, segments, segments.size() - 1, false, nullptr);
                if (!parent.IsOpen() && parent.Error() != NativeFileError::NotFound)
                    return Record(ChainError(parent.Error()), "the generation parent is not a real directory chain");
                const std::filesystem::path finalPath
                    = m_Request.ProjectRoot / std::filesystem::path(generation.RelativeRoot);

                NativeFileStatus existing;
                const NativeFileError inspected = parent.IsOpen()
                    ? GetStatusAt(parent, segments.back(), existing) : NativeFileError::NotFound;
                if (inspected != NativeFileError::None && inspected != NativeFileError::NotFound)
                    return Record(ChainError(inspected), "could not inspect the generation location");
                bool exists = inspected == NativeFileError::None;
                if (exists && !existing.IsDirectory)
                    return Record(ProjectCommitError::GenerationMismatch, "the generation location is not a real directory");

                std::string verifyError;
                if (!exists)
                {
                    if (generation.StagedDirectory.empty())
                        return Record(ProjectCommitError::GenerationMissing,
                            "the generation does not exist and no staged directory was supplied");
                    if (!CheckNotCancelled())
                        return false;
                    const VerifyStatus stagedStatus = VerifyGenerationDirectoryImpl(
                        generation.StagedDirectory, generation.Artifacts, true, m_Request.IsCancelled, verifyError);
                    if (stagedStatus != VerifyStatus::Verified)
                        return Record(stagedStatus == VerifyStatus::Cancelled ? ProjectCommitError::Cancelled
                                                                              : ProjectCommitError::GenerationMismatch,
                            "the staged generation failed verification: " + verifyError);
                    if (!Step(ProjectCommitHook::GenerationVerified, "staged") || !CheckNotCancelled())
                        return false;
                    if (!FlushTree(generation.StagedDirectory, verifyError))
                        return Record(ProjectCommitError::GenerationMismatch,
                            "the staged generation failed verification: " + verifyError);

                    // Missing parents are made without following links, so a link
                    // cannot redirect the no-replace rename outside the project.
                    const NativeFile ensured = OpenChain(m_Root, segments, segments.size() - 1, true, &m_Created);
                    if (!ensured.IsOpen())
                        return Record(ChainError(ensured.Error()), "the generation parent is not a real directory chain");
                    NativeFile hold;
                    if (!HoldRealDirectory(ensured, segments, hold))
                        return false;

                    if (!Step(ProjectCommitHook::BeforeGenerationMove, {}))
                        return false;

                    std::string publishError;
                    switch (PublishDirectoryNoReplace(generation.StagedDirectory, finalPath, publishError))
                    {
                        case DirectoryPublishStatus::Published:
                        case DirectoryPublishStatus::PublishedDurabilityUnconfirmed:
                            m_Result.Generation = ProjectCommitGenerationDisposition::Published;
                            return Step(ProjectCommitHook::GenerationPublished, {});
                        case DirectoryPublishStatus::AlreadyExists:
                            exists = true;  // lost a race to another publisher: adopt-or-fail below
                            break;
                        case DirectoryPublishStatus::Unsupported:
                            return Record(ProjectCommitError::Unsupported, publishError);
                        case DirectoryPublishStatus::Failed:
                            return Record(ProjectCommitError::GenerationPublishFailed, publishError);
                    }
                }

                if (!Step(ProjectCommitHook::GenerationVerified, "existing"))
                    return false;
                const VerifyStatus existingStatus = VerifyGenerationDirectoryImpl(
                    finalPath, generation.Artifacts, true, m_Request.IsCancelled, verifyError);
                if (existingStatus != VerifyStatus::Verified)
                    return Record(existingStatus == VerifyStatus::Cancelled ? ProjectCommitError::Cancelled
                                                                            : ProjectCommitError::GenerationMismatch,
                        "an existing generation does not match and is not replaced: " + verifyError);
                m_Result.Generation = ProjectCommitGenerationDisposition::AdoptedExisting;
                return Step(ProjectCommitHook::GenerationPublished, {});
            }

            bool WriteRevisionFile(const ProjectCommitFile& file)
            {
                if (!Step(ProjectCommitHook::BeforeRevisionFile, file.RelativePath) || !CheckNotCancelled())
                    return false;
                const std::vector<std::string> segments = SplitSegments(file.RelativePath);
                const NativeFile parent = OpenChain(m_Root, segments, segments.size() - 1, true, &m_Created);
                if (!parent.IsOpen())
                    return Record(ChainError(parent.Error()), "a revision file parent is not a real directory chain");

                NativeFile output = CreateFileAt(parent, segments.back());
                if (!output.IsOpen())
                    return Record(output.Error() == NativeFileError::Exists ? ProjectCommitError::RevisionFileExists
                                                                            : ChainError(output.Error()),
                        "could not exclusively create a revision file: " + file.RelativePath);
                NativeFileStatus created;
                if (output.GetStatus(created))
                    m_Created.push_back({ { segments.begin(), segments.end() - 1 }, segments.back(), created.Identity });
                if (!output.WriteAll(AsBytes(file.Bytes)) || !output.Flush())
                    return Record(ProjectCommitError::IoFailure, "could not write a revision file: " + file.RelativePath);
                output.Close();
                (void)parent.Flush();
                return Step(ProjectCommitHook::RevisionFileWritten, file.RelativePath);
            }

            bool CheckPointerTargets()
            {
                for (const std::string* path : { &m_NewManifest.ScenePath, &m_NewManifest.AssetRegistryPath,
                         &m_NewManifest.FabReceiptsPath })
                {
                    std::error_code filesystemError;
                    if (!path->empty()
                        && !std::filesystem::is_regular_file(m_Request.ProjectRoot / std::filesystem::path(*path), filesystemError))
                        return Record(ProjectCommitError::InvalidManifest,
                            "the candidate manifest names a file that does not exist: " + *path);
                }
                return true;
            }

            void RemoveCreatedEntries()
            {
                // Newest first: files before the directories created for them. Only
                // entries whose identity still matches what this transaction made.
                for (auto entry = m_Created.rbegin(); entry != m_Created.rend(); ++entry)
                {
                    const NativeFile parent = OpenChain(m_Root, entry->Parents, entry->Parents.size(), false, nullptr);
                    if (parent.IsOpen())
                        (void)RemoveAt(parent, entry->Name, entry->Identity);
                }
                m_Created.clear();
            }

            const ProjectCommitRequest& m_Request;
            ProjectManifest m_NewManifest;
            std::vector<std::string> m_ManifestSegments;
            NativeFile m_Root;
            NativeFile m_Lock;
            NativeFile m_ManifestParent;
            NativeFile m_ManifestHold;
            std::vector<CreatedEntry> m_Created;
            u64 m_PreviousRevision = 0;
            bool m_Crashed = false;
            ProjectCommitResult m_Result;
        };
    }

    bool IsProjectCommitSupported()
    {
        return HasNativeFileSupport();
    }

    ProjectCommitResult CommitProjectRevision(const ProjectCommitRequest& request)
    {
        if (IsProjectCommitSupported())
            return CommitTransaction(request).Run();
        ProjectCommitResult result;
        result.Outcome = ProjectCommitOutcome::NotCommitted;
        result.Error = ProjectCommitError::Unsupported;
        result.Message = "project commit needs no-replace directory publication and handle-relative "
                         "exclusive creation, which are not implemented on this platform. Nothing was changed.";
        return result;
    }
}
