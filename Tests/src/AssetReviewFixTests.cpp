#include "AssetReviewFixTests.h"
#include "TestSupport.h"
#include "ThreadCpuTime.h"

#include "Engine/Assets/AssetRegistry.h"
#include "Engine/Assets/AssetWatcher.h"
#include "Engine/Assets/FabProjectState.h"
#include "Engine/Assets/GltfImporter.h"
#include "Engine/Assets/LocalImports.h"
#include "Engine/Assets/MaterialAsset.h"
#include "Engine/Assets/MeshArtifact.h"
#include "Engine/Assets/ProjectManifest.h"
#include "Engine/Assets/TextureArtifact.h"
#include "Engine/Core/PathText.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if !defined(_WIN32)
    #include <signal.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

namespace
{
    using namespace Engine;

    bool Check(bool condition, std::string_view message)
    {
        if (!condition)
            std::cerr << "Asset review-fix test failed: " << message << '\n';
        return condition;
    }

    bool Contains(std::string_view text, std::string_view fragment)
    {
        return text.find(fragment) != std::string_view::npos;
    }

    // A unique directory that removes only itself. `EnterAsWorkingDirectory` is for the tests that
    // exercise the legacy cwd-relative cooked locations; it restores the previous directory.
    class ScopedFixture
    {
    public:
        ScopedFixture()
        {
            static std::atomic<u64> sequence { 0 };
            std::error_code error;
            m_Original = std::filesystem::current_path(error);
            m_Root = std::filesystem::temp_directory_path(error)
                / ("AssetReviewFixTests-" + std::to_string(static_cast<u64>(
                    std::chrono::steady_clock::now().time_since_epoch().count()))
                    + "-" + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
            m_Ready = !error && std::filesystem::create_directory(m_Root, error) && !error;
        }

        ~ScopedFixture()
        {
            std::error_code error;
            if (m_Entered)
                std::filesystem::current_path(m_Original, error);
            if (m_Ready)
                std::filesystem::remove_all(m_Root, error);
        }

        ScopedFixture(const ScopedFixture&) = delete;
        ScopedFixture& operator=(const ScopedFixture&) = delete;

        bool IsReady() const { return m_Ready; }
        const std::filesystem::path& Root() const { return m_Root; }
        std::filesystem::path Path(std::string_view name) const { return m_Root / std::string(name); }

        bool EnterAsWorkingDirectory()
        {
            std::error_code error;
            std::filesystem::current_path(m_Root, error);
            m_Entered = !error;
            return m_Entered;
        }

    private:
        std::filesystem::path m_Original;
        std::filesystem::path m_Root;
        bool m_Ready = false;
        bool m_Entered = false;
    };

    bool WriteText(const std::filesystem::path& path, std::string_view text)
    {
        std::error_code error;
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        return !error && static_cast<bool>(output);
    }

    std::string ReadText(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    // The pre-fix NormalizeSourcePath, kept verbatim as the independent oracle for the single-scan rewrite.
    std::string ReferenceNormalize(std::string_view sourcePath)
    {
        std::string normalized(sourcePath);
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        while (!normalized.empty() && std::isspace(static_cast<unsigned char>(normalized.back())))
            normalized.pop_back();
        while (!normalized.empty() && std::isspace(static_cast<unsigned char>(normalized.front())))
            normalized.erase(normalized.begin());
        while (normalized.rfind("./", 0) == 0)
            normalized.erase(0, 2);
        const bool isAbsolutePath = std::filesystem::path(normalized).is_absolute();
        while (!isAbsolutePath && !normalized.empty() && normalized.front() == '/')
            normalized.erase(normalized.begin());
        return normalized;
    }

    // ------------------------------------------------------------------ registry
    bool RegistryRejectsUnsaveableMetadata(const ScopedFixture& fixture)
    {
        bool passed = true;
        AssetRegistry registry;

        // A raw control byte inside a JSON name is accepted by cgltf; it must not poison the registry.
        const AssetHandle hostile = registry.RegisterAsset(AssetType::Mesh, "models/a.gltf",
            std::string("Bad\nName\x01 tail"));
        passed &= Check(hostile != kInvalidAssetHandle, "a hostile name still registers the asset");
        const AssetMetadata* stored = registry.GetAsset(hostile);
        passed &= Check(stored && stored->Name == "Bad Name  tail", "control characters in a name become spaces");

        const AssetHandle longName = registry.RegisterAsset(AssetType::Mesh, "models/long.gltf", std::string(1 << 20, 'n'));
        const AssetMetadata* longStored = registry.GetAsset(longName);
        passed &= Check(longStored && longStored->Name.size() == 256, "an oversized name is capped");

        passed &= Check(registry.RegisterAsset(AssetType::Mesh, "models/line\nbreak.gltf") == kInvalidAssetHandle,
            "a source path with a control character is refused");
        passed &= Check(registry.RegisterAsset(AssetType::Mesh, std::string(5000, 'p')) == kInvalidAssetHandle,
            "an oversized source path is refused");

        passed &= Check(!registry.SetAssetName(hostile, "two\nlines") && registry.GetAsset(hostile)->Name == "Bad Name  tail",
            "renaming to unsafe text is refused and leaves the name alone");
        passed &= Check(registry.SetAssetName(hostile, "Renamed") && registry.GetAsset(hostile)->Name == "Renamed",
            "a safe rename succeeds");

        const std::filesystem::path path = fixture.Path("registry/registry.spiralassets");
        passed &= Check(registry.SaveToFile(path), "a registry that took hostile names saves");
        AssetRegistry reloaded;
        passed &= Check(reloaded.LoadFromFile(path) && reloaded.GetAssets().size() == registry.GetAssets().size(),
            "the saved registry reloads");

        // A single oversized line is refused before it is parsed.
        std::ostringstream oversized;
        oversized << "SpiralAssetRegistry 2\nAsset 1 Mesh PhysicalFile \"" << std::string(20000, 'x') << "\" \"n\" \"\"\n";
        const std::filesystem::path oversizedPath = fixture.Path("registry/oversized.spiralassets");
        AssetRegistry untouched;
        passed &= Check(WriteText(oversizedPath, oversized.str()) && !untouched.LoadFromFile(oversizedPath)
            && untouched.GetAssets().empty(), "an oversized registry line is rejected");
        return passed;
    }

    bool NormalizeSourcePathIsLinearAndEquivalent()
    {
        bool passed = true;
        const std::vector<std::string> cases {
            "", " ", "./", "././a", "  ./  ./a", "\\a\\b", "//a//b", "/abs/path", " /abs ", "./ a", ".//a", "a/./b",
            "\t./x.gltf\n", "..\\up", "./.\\a", "   ", "\t\t./\t", "a b  ", ".", "./.", "./a/", "////", "/ /"
        };
        for (const std::string& item : cases)
            passed &= Check(AssetRegistry::NormalizeSourcePath(item) == ReferenceNormalize(item),
                "NormalizeSourcePath matches the reference for a short case");

        // A generated differential sweep over the characters the algorithm treats specially.
        const std::string alphabet = " ./\\a\t";
        u64 state = 0x9e3779b97f4a7c15ull;
        bool sweep = true;
        for (size_t round = 0; round < 4000; ++round)
        {
            std::string item;
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            const size_t length = static_cast<size_t>((state >> 33) % 14);
            for (size_t index = 0; index < length; ++index)
            {
                state = state * 6364136223846793005ull + 1442695040888963407ull;
                item.push_back(alphabet[static_cast<size_t>((state >> 33) % alphabet.size())]);
            }
            sweep = sweep && AssetRegistry::NormalizeSourcePath(item) == ReferenceNormalize(item);
        }
        passed &= Check(sweep, "NormalizeSourcePath matches the reference over 4000 generated strings");

        // 2 MiB of "./" cost 7.1 s with one erase per token (review measurement); one scan is linear.
        const auto hostile = [](size_t tokens)
        {
            std::string text;
            for (size_t index = 0; index < tokens; ++index)
                text += "./";
            return text + "target.gltf";
        };
        const std::string shorter = hostile(128 * 1024);
        const std::string longer = hostile(1024 * 1024);
        bool normalized = true;
        const auto normalize = [&normalized](const std::string& text)
        {
            normalized = normalized && AssetRegistry::NormalizeSourcePath(text) == "target.gltf";
        };
        const double growth = SpiralTests::CpuGrowth([&] { normalize(shorter); }, [&] { normalize(longer); });
        std::cout << "note: NormalizeSourcePath needs " << growth << " times the CPU for 8 times the './' run\n";
        passed &= Check(normalized, "a long './' run normalizes to the file name");
        passed &= Check(growth < 22.0, "NormalizeSourcePath is linear in the input length (8 expected, 64 quadratic)");
        return passed;
    }

    // ------------------------------------------------------------------ glTF importer
    std::string TriangleGltf(const std::string& meshName, const std::string& bufferUri, const std::string& extra = {},
        const std::string& indicesAccessor = {})
    {
        // 3 vertices (36 bytes) followed by three u16 indices (6 bytes, padded to 8).
        std::string json = "{\"asset\":{\"version\":\"2.0\"}";
        json += extra;
        json += ",\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}]";
        json += ",\"meshes\":[{\"name\":\"" + meshName + "\",\"primitives\":[{\"attributes\":{\"POSITION\":0}";
        json += ",\"indices\":1}]}]";
        json += ",\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},";
        json += indicesAccessor.empty()
            ? "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}" : indicesAccessor;
        json += "],\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}]";
        json += ",\"buffers\":[{\"uri\":\"" + bufferUri + "\",\"byteLength\":44}]}";
        return json;
    }

    std::string TriangleBuffer()
    {
        const float positions[9] { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
        std::string bytes(reinterpret_cast<const char*>(positions), sizeof(positions));
        const unsigned char indices[8] { 0, 0, 1, 0, 2, 0, 0, 0 };
        bytes.append(reinterpret_cast<const char*>(indices), sizeof(indices));
        return bytes;
    }

    bool GltfImporterRejectsHostileInputs(ScopedFixture& fixture)
    {
        bool passed = true;
        if (!Check(fixture.EnterAsWorkingDirectory(), "importer fixtures run in their own working directory"))
            return false;
        const std::string buffer = TriangleBuffer();

        const auto importFrom = [&](const std::string& gltfName, const std::string& json, AssetRegistry& registry,
            const AssetPathResolver& resolver = {})
        {
            WriteText(fixture.Path(gltfName), json);
            registry.SetCookedArtifactBasePath(fixture.Path("Assets"));
            return GltfImporter::Import(fixture.Path(gltfName), registry, resolver);
        };
        WriteText(fixture.Path("tri.bin"), buffer);

        {
            // A raw control byte plus a JSON escape inside the mesh name used to make the registry unsaveable.
            AssetRegistry registry;
            const GltfImportResult result = importFrom("named.gltf",
                TriangleGltf(std::string("Cube\\nBody\x01") + "Z", "tri.bin"), registry);
            passed &= Check(result.Succeeded, "a valid triangle with an awkward name imports: " + result.Error);
            const AssetMetadata* mesh = registry.GetAsset(result.MeshAsset);
            passed &= Check(mesh && mesh->Name == "Cube Body Z", "the mesh name is JSON-decoded and sanitized");
            passed &= Check(registry.SaveToFile(fixture.Path("named.spiralassets")), "the registry stays saveable");
        }
        {
            AssetRegistry registry;
            const GltfImportResult result = importFrom("draco.gltf",
                TriangleGltf("m", "tri.bin", ",\"extensionsRequired\":[\"KHR_draco_mesh_compression\"]"), registry);
            passed &= Check(!result.Succeeded && Contains(result.Error, "KHR_draco_mesh_compression")
                && registry.GetAssets().empty(), "a required geometry-compression extension is rejected");
        }
        {
            AssetRegistry registry;
            const GltfImportResult result = importFrom("sparse.gltf", TriangleGltf("m", "tri.bin", {},
                "{\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\",\"sparse\":{\"count\":1,"
                "\"indices\":{\"bufferView\":1,\"componentType\":5121},\"values\":{\"bufferView\":1}}}"), registry);
            passed &= Check(!result.Succeeded && registry.GetAssets().empty(),
                "a sparse index accessor no longer imports as collapsed triangles");
        }
        {
            AssetRegistry registry;
            const GltfImportResult result = importFrom("noview.gltf", TriangleGltf("m", "tri.bin", {},
                "{\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}"), registry);
            passed &= Check(!result.Succeeded && Contains(result.Error, "no bufferView"),
                "a bufferView-less index accessor is rejected");
        }
        for (const char* uri : { "../outside.bin", "sub/../../outside.bin", "%2e%2e/outside.bin", "/etc/hostname", "file://x" })
        {
            AssetRegistry registry;
            const GltfImportResult result = importFrom("escape.gltf", TriangleGltf("m", uri), registry);
            passed &= Check(!result.Succeeded && Contains(result.Error, "not allowed"),
                std::string("buffer URI '") + uri + "' is refused");
        }
        {
            // 4 * (2^62 + 1 - 1) wraps to zero in cgltf's size check; the independent bounds reject it first.
            AssetRegistry registry;
            const GltfImportResult result = importFrom("wrap.gltf", TriangleGltf("m", "tri.bin", {},
                "{\"bufferView\":1,\"componentType\":5125,\"count\":4611686018427387905,\"type\":\"SCALAR\"}"), registry);
            passed &= Check(!result.Succeeded && Contains(result.Error, "glTF structure is invalid"),
                "an overflowing accessor count is rejected before cgltf_validate scans it");
        }
        {
            // A manifest-relative project outside every cwd/executable ancestor needs its own resolver.
            const std::filesystem::path project = fixture.Path("project-root");
            WriteText(project / "models/tri.gltf", TriangleGltf("tri", "tri.bin"));
            WriteText(project / "models/tri.bin", buffer);
            const AssetPathResolver resolver = [project](std::string_view relative)
            {
                return project / std::filesystem::path(std::string(relative));
            };
            AssetRegistry withoutResolver;
            const GltfImportResult missing = GltfImporter::Import("models/tri.gltf", withoutResolver);
            AssetRegistry withResolver;
            withResolver.SetCookedArtifactBasePath(fixture.Path("Assets"));
            const GltfImportResult found = GltfImporter::Import("models/tri.gltf", withResolver, resolver);
            passed &= Check(!missing.Succeeded && Contains(missing.Error, "no file"),
                "the default search does not find a project-relative file outside the working directory");
            passed &= Check(found.Succeeded, "the project resolver finds and imports it: " + found.Error);
        }
        return passed;
    }

    // ------------------------------------------------------------------ watcher
    bool WatcherUsesExplicitProjectRoot(ScopedFixture& fixture)
    {
        bool passed = true;
        const std::filesystem::path project = fixture.Path("watched-project");
        const std::filesystem::path file = project / "assets/data.bin";
        WriteText(file, "one");

        AssetRegistry registry;
        const AssetHandle handle = registry.RegisterAsset(AssetType::Mesh, "assets/data.bin", "Data");

        AssetWatcher defaultWatcher;
        defaultWatcher.SyncRegistry(registry);
        passed &= Check(defaultWatcher.GetTrackedCount() == 1 && defaultWatcher.GetMissingCount() == 1,
            "without a resolver a project-relative source outside the cwd ancestors is reported missing");

        AssetWatcher watcher;
        watcher.SetPathResolver([project](std::string_view relative)
        {
            return project / std::filesystem::path(std::string(relative));
        });
        watcher.SyncRegistry(registry);
        passed &= Check(watcher.GetTrackedCount() == 1 && watcher.GetMissingCount() == 0,
            "an explicit project root finds the source");
        passed &= Check(watcher.Poll(registry).empty(), "an unchanged file produces no event");

        WriteText(file, "longer contents");
        std::vector<AssetWatchEvent> events = watcher.Poll(registry);
        passed &= Check(events.size() == 1 && events[0].Handle == handle
            && events[0].EventType == AssetWatchEventType::Modified && events[0].ResolvedPath == file,
            "a content change is a Modified event for the resolved path");
        passed &= Check(watcher.Poll(registry).empty(), "the change is reported once");

        WriteText(file, "third version, again longer");
        watcher.Acknowledge(handle);
        passed &= Check(watcher.Poll(registry).empty(), "Acknowledge records the new state without an event");

        std::error_code error;
        std::filesystem::remove(file, error);
        events = watcher.Poll(registry);
        passed &= Check(events.size() == 1 && events[0].EventType == AssetWatchEventType::Deleted
            && watcher.GetMissingCount() == 1, "removal is a Deleted event");
        passed &= Check(watcher.Poll(registry).empty(), "deletion is reported once");

        WriteText(file, "back");
        events = watcher.Poll(registry);
        passed &= Check(events.size() == 1 && events[0].EventType == AssetWatchEventType::Restored
            && watcher.GetMissingCount() == 0, "reappearance is a Restored event");

        // The interval gate skips a poll entirely, then yields to the next permitted one.
        watcher.SetMinimumPollInterval(std::chrono::hours(1));
        passed &= Check(watcher.Poll(registry).empty(), "the first throttled poll establishes the clock");
        WriteText(file, "changed during the throttle window");
        passed &= Check(watcher.Poll(registry).empty(), "a poll inside the interval returns nothing");
        watcher.SetMinimumPollInterval(std::chrono::milliseconds(0));
        events = watcher.Poll(registry);
        passed &= Check(events.size() == 1 && events[0].EventType == AssetWatchEventType::Modified,
            "the change surfaces once polling is allowed again");

        // Registry reconciliation keeps tracking consistent when assets come and go.
        AssetRegistry smaller;
        smaller.RegisterAsset(AssetType::Mesh, "assets/other.bin", "Other");
        watcher.SyncRegistry(smaller);
        passed &= Check(watcher.GetTrackedCount() == 1 && watcher.GetMissingCount() == 1,
            "tracking follows the registry (old asset dropped, new one tracked)");
        return passed;
    }

    // Protects: a poll in a quiet project costs one file query per asset and nothing else, and its
    // own bookkeeping grows with the asset count, not with its square.
    // Oracle: exact counts of file queries and path resolutions, and the CPU growth of a poll whose
    // sources resolve to an empty path, which the system rejects without disk work.
    bool WatcherScalesLinearly(ScopedFixture& fixture)
    {
        constexpr size_t kAssets = 200;
        constexpr size_t kPolls = 20;
        const std::filesystem::path project = fixture.Path("many-assets");
        AssetRegistry registry;
        for (size_t index = 0; index < kAssets; ++index)
        {
            const std::string relative = "a/f" + std::to_string(index) + ".bin";
            WriteText(project / relative, "x");
            registry.RegisterAsset(AssetType::Mesh, relative, "n" + std::to_string(index));
        }
        size_t resolutions = 0;
        AssetWatcher watcher;
        watcher.SetPathResolver([&resolutions, project](std::string_view relative)
        {
            ++resolutions;
            return project / std::filesystem::path(std::string(relative));
        });
        watcher.SyncRegistry(registry);
        bool passed = Check(watcher.GetTrackedCount() == kAssets && watcher.GetMissingCount() == 0,
            "every asset is tracked");
        passed &= Check(watcher.GetFileQueryCount() == kAssets && resolutions == kAssets,
            "tracking an asset resolves and queries its file once");

        const auto pollQuietly = [&]
        {
            size_t events = 0;
            for (size_t poll = 0; poll < kPolls; ++poll)
                events += watcher.Poll(registry).size();
            return events;
        };
        size_t queries = watcher.GetFileQueryCount();
        resolutions = 0;
        passed &= Check(pollQuietly() == 0, "a quiet project emits no events");
        passed &= Check(watcher.GetFileQueryCount() - queries == kAssets * kPolls,
            "a steady-state poll queries each file exactly once");
        passed &= Check(resolutions == 0, "a steady-state poll searches for no path again");

        std::error_code error;
        std::filesystem::remove(project / "a/f7.bin", error);
        passed &= Check(watcher.Poll(registry).size() == 1, "the removed file is reported");
        queries = watcher.GetFileQueryCount();
        resolutions = 0;
        passed &= Check(pollQuietly() == 0 && watcher.GetFileQueryCount() - queries == kAssets * kPolls
            && resolutions == kPolls, "only a missing file is searched for again, once per poll");

        watcher.SetMinimumPollInterval(std::chrono::hours(1));
        queries = watcher.GetFileQueryCount();
        passed &= Check(pollQuietly() == 0 && watcher.GetFileQueryCount() == queries,
            "a poll inside the minimum interval queries no file");

        AssetRegistry registries[2];
        AssetWatcher watchers[2];
        constexpr size_t kCounts[2] = { 750, 9000 };
        for (size_t size = 0; size < 2; ++size)
        {
            for (size_t index = 0; index < kCounts[size]; ++index)
                registries[size].RegisterAsset(AssetType::Mesh, "f" + std::to_string(index) + ".bin", "n");
            watchers[size].SetPathResolver([](std::string_view) { return std::filesystem::path(); });
            watchers[size].SyncRegistry(registries[size]);
            passed &= Check(watchers[size].GetTrackedCount() == kCounts[size], "every generated asset is tracked");
        }
        const double growth = SpiralTests::CpuGrowth([&] { watchers[0].Poll(registries[0]); },
            [&] { watchers[1].Poll(registries[1]); });
        std::cout << "note: a poll needs " << growth << " times the CPU for 12 times the assets\n";
        // A record lookup that scans costs about 30: a Debug scan is cheap next to the linear work.
        passed &= Check(growth < 20.0, "the poll bookkeeping is linear in the asset count (12 expected)");
        return passed;
    }

    // ------------------------------------------------------------------ artifacts
    std::string MeshHeader(u64 vertexCount, u64 indexCount, u64 primitiveCount)
    {
        std::ostringstream text;
        text << "SpiralMeshArtifact 2\nSource \"x\"\nMeshAsset 1\nVertexLayout PositionNormalColorUV32F\n"
             << "VertexStrideBytes 44\nVertexCount " << vertexCount << "\nIndexFormat UInt32\nIndexStrideBytes 4\n"
             << "IndexCount " << indexCount << "\nPrimitiveCount " << primitiveCount << '\n';
        return text.str();
    }

    bool ArtifactsRejectUnsatisfiableCounts(ScopedFixture& fixture)
    {
        bool passed = true;
        {
            // ~300 bytes declaring the admitted maximum vertex count: it used to value-initialize ~738 MB first.
            const std::filesystem::path path = fixture.Path("hostile.spiralmesh");
            WriteText(path, MeshHeader(16777216, 3, 1) + "Primitive 0 0 0 0 0 12\nVertices\n0 0 0\n");
            MeshArtifact artifact;
            std::string error;
            bool loaded = false;
            const double milliseconds = SpiralTests::CpuMillisecondsOf([&] { loaded = LoadMeshArtifact(path, artifact, error); });
            std::cout << "note: hostile mesh header rejected in " << milliseconds << " CPU ms\n";
            passed &= Check(!loaded && Contains(error, "shorter than its declared counts"),
                "a mesh header whose counts exceed the file is rejected up front: " + error);
            passed &= Check(milliseconds < 250.0, "the rejection does not allocate and zero-fill the declared vertices");

            WriteText(path, MeshHeader(3, 50331648, 16777216) + "Primitive 0 0 0 0 0 12\n");
            passed &= Check(!LoadMeshArtifact(path, artifact, error) && Contains(error, "shorter than its declared counts"),
                "a huge primitive count is rejected before the primitive table is sized");
        }
        {
            const std::filesystem::path path = fixture.Path("hostile.spiraltexture");
            WriteText(path, "SpiralTextureArtifact 2\nSource \"x\"\nTextureAsset 1\nRole BaseColor\nColorSpace Srgb\n"
                "TargetProfile RGBAFallback\nCookedFormat R8G8B8A8Srgb\nHasAlpha 1\nMipCount 1\nMip 1 1 0 4\n"
                "PayloadBytes 1073741824\nPayload\nabcd");
            TextureArtifact artifact;
            std::string error;
            bool loaded = false;
            const double milliseconds = SpiralTests::CpuMillisecondsOf([&] { loaded = LoadTextureArtifact(path, artifact, error); });
            std::cout << "note: hostile texture header rejected in " << milliseconds << " CPU ms\n";
            passed &= Check(!loaded && Contains(error, "payload length does not match"),
                "a texture whose payload header exceeds the file is rejected before resize: " + error);
            passed &= Check(milliseconds < 100.0, "the rejection does not zero-fill a gigabyte");
        }
        return passed;
    }

    MeshArtifact MakeMesh(std::string_view source)
    {
        MeshArtifact mesh;
        std::string error;
        CreateDefaultSceneMeshArtifact(7, mesh, error);
        mesh.SourcePath = std::string(source);
        return mesh;
    }

    TextureArtifact MakeTexture(u8 value)
    {
        TextureArtifact artifact;
        artifact.Asset = 5;
        artifact.SourcePath = "t";
        artifact.Role = TextureRole::BaseColor;
        artifact.ColorSpace = TextureColorSpace::Srgb;
        artifact.TargetProfile = TextureTargetProfile::RGBAFallback;
        artifact.CookedFormat = TextureCookedFormat::R8G8B8A8Srgb;
        artifact.HasAlpha = true;
        artifact.Mips = {{ 1, 1, 0, 4 }};
        artifact.Payload = { value, value, value, 255 };
        return artifact;
    }

    bool CountDirectoryEntries(const std::filesystem::path& directory, size_t& count)
    {
        std::error_code error;
        count = 0;
        for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
            ++count;
        return !error;
    }

    bool ArtifactStoresPublishAtomically(ScopedFixture& fixture)
    {
        bool passed = true;
        if (!Check(fixture.EnterAsWorkingDirectory(), "store fixtures run in their own working directory"))
            return false;

        // A bare file name has no parent directory; create_directories("") fails with EINVAL.
        std::string error;
        passed &= Check(StoreTextureArtifact("bare.spiraltexture", MakeTexture(9), error), "a bare texture file name stores: " + error);
        TextureArtifact loadedTexture;
        passed &= Check(LoadTextureArtifact("bare.spiraltexture", loadedTexture, error) && loadedTexture.Payload[0] == 9,
            "the bare-name texture reloads");
        passed &= Check(StoreMeshArtifact("bare.spiralmesh", MakeMesh("bare"), error), "a bare mesh file name stores: " + error);

        size_t entries = 0;
        passed &= Check(CountDirectoryEntries(fixture.Root(), entries) && entries == 2,
            "no .tmp.* residue is left beside the published artifacts");

#if defined(GE_PLATFORM_LINUX)
        // Four processes publish different artifacts to the same path. With a per-process counter every
        // child inherits the same temp name, so their bytes interleave into one corrupt file.
        const std::filesystem::path shared = fixture.Path("shared/race.spiralmesh");
        std::filesystem::create_directories(shared.parent_path());
        constexpr int kChildren = 4;
        constexpr int kRounds = 12;
        std::vector<std::string> sources;
        for (int child = 0; child < kChildren; ++child)
            sources.push_back(std::string(8000 + child * 3000, static_cast<char>('a' + child)));
        std::vector<pid_t> pids;
        for (int child = 0; child < kChildren; ++child)
        {
            const pid_t pid = ::fork();
            if (pid == 0)
            {
                const MeshArtifact mesh = MakeMesh(sources[static_cast<size_t>(child)]);
                std::string childError;
                for (int round = 0; round < kRounds; ++round)
                    if (!StoreMeshArtifact(shared, mesh, childError))
                        ::_exit(3);
                ::_exit(0);
            }
            pids.push_back(pid);
        }
        bool childrenSucceeded = true;
        for (const pid_t pid : pids)
        {
            int status = 0;
            childrenSucceeded = childrenSucceeded && ::waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        MeshArtifact raced;
        passed &= Check(childrenSucceeded, "every concurrent writer completes");
        passed &= Check(LoadMeshArtifact(shared, raced, error), "the contended artifact is intact: " + error);
        passed &= Check(std::find(sources.begin(), sources.end(), raced.SourcePath) != sources.end(),
            "the published artifact is exactly one writer's content");
        passed &= Check(CountDirectoryEntries(shared.parent_path(), entries) && entries == 1,
            "contended publishing leaves no temporary files");
#endif
        return passed;
    }

    // ------------------------------------------------------------------ material
    bool MaterialRoundTripsExactly(ScopedFixture& fixture)
    {
        bool passed = true;
        MaterialAsset material;
        material.Name = "m";
        material.Roughness = std::bit_cast<float>(0x3eaaaaaau); // 0.33333334f, six digits would lose bits
        material.BaseColor = { 0.1234567f, 0.7654321f, 1.0f };
        material.Metallic = 0.0000123f;
        const std::filesystem::path path = fixture.Path("exact.spiralmat");
        MaterialAsset loaded;
        passed &= Check(material.SaveToFile(path) && MaterialAsset::LoadFromFile(path, loaded), "a precise material saves and loads");
        passed &= Check(loaded.Roughness == material.Roughness && loaded.BaseColor.X == material.BaseColor.X
            && loaded.BaseColor.Y == material.BaseColor.Y && loaded.Metallic == material.Metallic, "the reloaded material is bit-identical (exact float compare)");

        MaterialAsset nonFinite;
        nonFinite.Roughness = std::numeric_limits<float>::quiet_NaN();
        nonFinite.Metallic = std::numeric_limits<float>::infinity();
        nonFinite.EmissiveStrength = std::numeric_limits<float>::quiet_NaN();
        const std::filesystem::path nanPath = fixture.Path("nan.spiralmat");
        MaterialAsset nanLoaded;
        passed &= Check(nonFinite.SaveToFile(nanPath) && MaterialAsset::LoadFromFile(nanPath, nanLoaded),
            "a NaN field no longer produces a file LoadFromFile rejects");
        passed &= Check(nanLoaded.Roughness == MaterialAsset {}.Roughness && nanLoaded.Metallic == MaterialAsset {}.Metallic
            && nanLoaded.EmissiveStrength == MaterialAsset {}.EmissiveStrength && IsValidMaterialAssetValues(nanLoaded),
            "NaN and infinity fall back to the default, and the result passes the publication gate");

        // BaseColor above 1 is clamped by the loader exactly as the validity gate requires.
        std::string text = ReadText(path);
        const size_t colorLine = text.find("BaseColor ");
        const size_t lineEnd = text.find('\n', colorLine);
        text.replace(colorLine, lineEnd - colorLine, "BaseColor 2 2 2");
        const std::filesystem::path brightPath = fixture.Path("bright.spiralmat");
        MaterialAsset bright;
        passed &= Check(WriteText(brightPath, text) && MaterialAsset::LoadFromFile(brightPath, bright)
            && bright.BaseColor.X == 1.0f && IsValidMaterialAssetValues(bright),
            "an out-of-range BaseColor loads clamped to a value every gate accepts");

        MaterialAsset invalid;
        invalid.AlphaMode = static_cast<MaterialAlphaMode>(99);
        const std::filesystem::path invalidPath = fixture.Path("invalid.spiralmat");
        passed &= Check(!invalid.SaveToFile(invalidPath) && !std::filesystem::exists(invalidPath),
            "an unrepairable material is refused instead of written");
        return passed;
    }
}

namespace SpiralTests
{
    bool TestAssetRegistryRejectsUnsaveableMetadataAndNormalizesLinearly()
    {
        ScopedFixture fixture;
        if (!Check(fixture.IsReady(), "fixture root is available"))
            return false;
        bool passed = true;
        passed &= RegistryRejectsUnsaveableMetadata(fixture);
        passed &= NormalizeSourcePathIsLinearAndEquivalent();
        return passed;
    }

    bool TestAssetWatcherUsesExplicitProjectRootAndReportsEveryTransition()
    {
        ScopedFixture fixture;
        return Check(fixture.IsReady(), "fixture root is available") && WatcherUsesExplicitProjectRoot(fixture);
    }

    bool TestAssetWatcherScalesLinearlyWithAssetCount()
    {
        ScopedFixture fixture;
        return Check(fixture.IsReady(), "fixture root is available") && WatcherScalesLinearly(fixture);
    }

    bool TestGltfImporterRejectsUnsupportedEncodingsAndEscapingBuffers()
    {
        ScopedFixture fixture;
        return Check(fixture.IsReady(), "fixture root is available") && GltfImporterRejectsHostileInputs(fixture);
    }

    // Two placements of one mesh, one shrunk and moved, one only moved.
    bool TestGltfImportPlacesEveryNodeAndKeepsEarlierImports()
    {
        ScopedFixture fixture;
        if (!Check(fixture.IsReady() && fixture.EnterAsWorkingDirectory(), "fixture root is available"))
            return false;
        std::string json = TriangleGltf("tri", "tri.bin");
        const auto replace = [&json](const std::string& from, const std::string& to)
        {
            json.replace(json.find(from), from.size(), to);
        };
        replace("\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}]",
            "\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{\"mesh\":0,\"translation\":[2,0,0],"
            "\"scale\":[0.008,0.008,0.008]},{\"mesh\":0,\"translation\":[0,0,5]}]");
        WriteText(fixture.Path("tri.bin"), TriangleBuffer());
        WriteText(fixture.Path("two.gltf"), json);

        AssetRegistry registry;
        registry.SetCookedArtifactBasePath(fixture.Path("Assets"));
        const GltfImportResult first = GltfImporter::Import(fixture.Path("two.gltf"), registry);
        MeshArtifact mesh;
        std::string error;
        if (!Check(first.Succeeded && ResolveMeshArtifact(registry, first.MeshAsset, mesh, error),
                "two placements import: " + first.Error + error))
            return false;
        bool passed = Check(first.PartCount == 2 && first.TriangleCount == 2 && mesh.Vertices.size() == 6,
            "each node that shows the mesh is a part of the model");
        const float expected[6][3] { { -2.0f, 0, 0 }, { -2.008f, 0, 0 }, { -2.0f, 0.008f, 0 },
            { 0, 0, 5 }, { -1, 0, 5 }, { 0, 1, 5 } };
        for (size_t vertex = 0; vertex < 6 && mesh.Vertices.size() == 6; ++vertex)
            for (size_t axis = 0; axis < 3; ++axis)
                passed &= Check(std::abs(mesh.Vertices[vertex].Position[axis] - expected[vertex][axis]) < 1e-5f,
                    "node scale and translation are applied and X is mirrored, vertex " + std::to_string(vertex));
        // The source triangle faces +Z; mirroring X must not turn it away.
        for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3)
        {
            const float* a = mesh.Vertices[mesh.Indices[index]].Position;
            const float* b = mesh.Vertices[mesh.Indices[index + 1]].Position;
            const float* c = mesh.Vertices[mesh.Indices[index + 2]].Position;
            const float z = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
            passed &= Check(z > 0.0f && mesh.Vertices[mesh.Indices[index]].Normal[2] > 0.99f,
                "the mirrored triangle keeps facing its front");
        }

        // The same file with its buffer inside the JSON.
        std::string embedded = json;
        embedded.replace(embedded.find("tri.bin"), 7,
            "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=");
        WriteText(fixture.Path("embedded.gltf"), embedded);
        const GltfImportResult inside = GltfImporter::Import(fixture.Path("embedded.gltf"), registry);
        passed &= Check(inside.Succeeded && inside.TriangleCount == 2, "embedded buffers import: " + inside.Error);

        // A cooked mesh without the converter's mark is what the earlier importer left behind.
        std::filesystem::remove(std::filesystem::path(first.CookedPath).concat(".converted"));
        const std::string before = ReadText(first.CookedPath);
        const GltfImportResult again = GltfImporter::Import(fixture.Path("two.gltf"), registry);
        passed &= Check(again.Succeeded && again.MeshAsset != first.MeshAsset && registry.Contains(first.MeshAsset)
            && ReadText(first.CookedPath) == before && Contains(again.Note, "earlier version"),
            "an earlier import keeps its handle and cooked bytes, and the user is told: " + again.Error);
        const GltfImportResult third = GltfImporter::Import(fixture.Path("two.gltf"), registry);
        passed &= Check(third.Succeeded && third.MeshAsset == again.MeshAsset,
            "a further import updates the corrected model in place: " + third.Error);

        // A failure after conversion leaves the registry as it was.
        const size_t assets = registry.GetAssets().size();
        WriteText(fixture.Path("tri.bin"), "short");
        const GltfImportResult failed = GltfImporter::Import(fixture.Path("two.gltf"), registry);
        passed &= Check(!failed.Succeeded && registry.GetAssets().size() == assets && ReadText(first.CookedPath) == before,
            "a failed reimport changes nothing");
        return passed;
    }

    // The oracle of these tests is the folder itself: every file with its bytes.
    using FolderBytes = std::map<std::string, std::string>;
    static FolderBytes ReadFolder(const std::filesystem::path& folder)
    {
        FolderBytes files;
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator entry(folder, error); !error && entry != std::filesystem::recursive_directory_iterator();
            entry.increment(error))
            files[PathToUtf8(entry->path().lexically_relative(folder))]
                = entry->is_regular_file() ? ReadText(entry->path()) : std::string("<folder>");
        return files;
    }

    // A triangle `size` units long that wears one 1x1 texture.
    static void WriteModel(const std::filesystem::path& file, const std::string& size)
    {
        std::string json = TriangleGltf("tri", "tri.bin", ",\"images\":[{\"uri\":\"data:image/png;base64,"
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==\"}],"
            "\"textures\":[{\"source\":0}],\"materials\":[{\"name\":\"Skin\",\"pbrMetallicRoughness\":"
            "{\"baseColorTexture\":{\"index\":0}}}]");
        json.replace(json.find("{\"mesh\":0}"), 10, "{\"mesh\":0,\"scale\":[" + size + "," + size + "," + size + "]}");
        json.replace(json.find("\"indices\":1}"), 12, "\"indices\":1,\"material\":0}");
        json.replace(json.find("{\"POSITION\":0}"), 14, "{\"POSITION\":0,\"TEXCOORD_0\":2}");
        json.insert(json.find("],\"bufferViews\""), ",{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"}");
        WriteText(file, json);
        WriteText(file.parent_path() / "tri.bin", TriangleBuffer());
    }

    // `named` is the folder as the manifest writes it. Earlier versions named it absolutely, or from the
    // Editor's working folder; empty is relative to the manifest.
    static bool SaveProject(const std::filesystem::path& root, const AssetRegistry& registry, const std::filesystem::path& named)
    {
        ProjectManifest manifest;
        manifest.ScenePath = PathToUtf8(named / "Scenes/Main.spiral");
        manifest.AssetRegistryPath = PathToUtf8(named / "Assets/assets.spiralassets");
        std::string error;
        return registry.SaveToFile(root / "Assets/assets.spiralassets") && WriteText(root / "Scenes/Main.spiral", "scene")
            && StoreProjectManifest(root / "game.spiralproject", manifest, error);
    }

    static float ModelSize(const AssetRegistry& registry, AssetHandle mesh)
    {
        MeshArtifact artifact;
        std::string error;
        float size = -1.0f;
        if (ResolveMeshArtifact(registry, mesh, artifact, error))
            for (const MeshArtifactVertex& vertex : artifact.Vertices)
                size = std::max(size, std::abs(vertex.Position[0]));
        return size;
    }

    static size_t ResolvedTextures(const AssetRegistry& registry)
    {
        size_t count = 0;
        TextureArtifact texture;
        std::string error;
        for (const AssetMetadata& asset : registry.GetAssets())
            count += asset.Type == AssetType::Texture
                && ResolveTextureArtifact(registry, asset.Handle, TextureTargetProfile::RGBAFallback, texture, error);
        return count;
    }

    bool TestCopiedProjectsKeepTheirOwnImports()
    {
        ScopedFixture fixture;
        if (!Check(fixture.IsReady() && fixture.EnterAsWorkingDirectory(), "fixture root is available"))
            return false;
        const std::filesystem::path original = fixture.Path("original");
        const std::filesystem::path source = fixture.Path("downloads/tri.gltf");
        WriteModel(source, "1");
        AssetRegistry registry;
        registry.SetCookedArtifactBasePath(original / "Assets");
        const GltfImportResult first = GltfImporter::Import(source, registry);
        const AssetHandle material = registry.RegisterAsset(AssetType::Material, PathToUtf8(original / "Assets/skin.spiralmat"));
        bool passed = Check(first.Succeeded && MaterialAsset {}.SaveToFile(original / "Assets/skin.spiralmat")
            && SaveProject(original, registry, original), "the first project is made: " + first.Error);

        // One copied, one made the same way that is then moved; both manifests name `original`.
        const std::filesystem::path copy = fixture.Path("elsewhere/copy");
        std::error_code error;
        std::filesystem::create_directories(copy.parent_path(), error);
        std::filesystem::copy(original, copy, std::filesystem::copy_options::recursive, error);
        passed &= Check(!error, "the project folder is copied");
        const FolderBytes originalBefore = ReadFolder(original);

        FabProjectState opened;
        std::string problem;
        passed &= Check(LoadFabProjectState(copy, "game.spiralproject", {}, opened, problem)
            && opened.Registry.GetCookedArtifactBasePath() == copy / "Assets" && opened.Registry.GetAsset(material)
            && opened.Registry.GetAsset(material)->SourcePath == "Assets/skin.spiralmat"
            && opened.Manifest.ScenePath == "Scenes/Main.spiral", "the copy opens its own files, not the original's: " + problem);
        WriteModel(source, "3");
        const GltfImportResult again = GltfImporter::Import(source, opened.Registry);
        passed &= Check(again.Succeeded && again.MeshAsset == first.MeshAsset, "the copy imports the changed model again: " + again.Error);
        passed &= Check(ModelSize(opened.Registry, first.MeshAsset) == 3.0f && ResolvedTextures(opened.Registry) == 1,
            "the copy shows the new model with its texture");
        passed &= Check(ModelSize(registry, first.MeshAsset) == 1.0f && ResolvedTextures(registry) == 1,
            "the original still shows the old model");
        passed &= Check(ReadFolder(original) == originalBefore, "no byte of the original project changed");

        // Moved, with neither the old folder nor the source left.
        const std::filesystem::path moved = fixture.Path("moved");
        std::filesystem::rename(original, moved, error);
        std::filesystem::remove_all(fixture.Path("downloads"), error);
        FabProjectState movedState;
        passed &= Check(LoadFabProjectState(moved, "game.spiralproject", {}, movedState, problem)
            && ModelSize(movedState.Registry, first.MeshAsset) == 1.0f && ResolvedTextures(movedState.Registry) == 1,
            "the moved project shows its model: " + problem);
        passed &= Check(ReadFolder(moved) == originalBefore, "opening the moved project changes nothing");

        // The same for a project that New Project named from the working folder.
        AssetRegistry fromWorkingFolder = registry;
        fromWorkingFolder.RegisterAsset(AssetType::Material, "output/projects/original/Assets/other.spiralmat");
        MaterialAsset {}.SaveToFile(moved / "Assets/other.spiralmat");
        FabProjectState relative;
        passed &= Check(SaveProject(moved, fromWorkingFolder, "output/projects/original")
            && LoadFabProjectState(moved, "game.spiralproject", {}, relative, problem)
            && ModelSize(relative.Registry, first.MeshAsset) == 1.0f
            && relative.Registry.FindAssetByPath(AssetType::Material, "Assets/other.spiralmat") != kInvalidAssetHandle,
            "a project named from the working folder opens where it was moved to: " + problem);
        return passed;
    }

    bool TestProjectsFromBeforeOwnTheirImportsAfterOpening()
    {
        ScopedFixture fixture;
        if (!Check(fixture.IsReady() && fixture.EnterAsWorkingDirectory(), "fixture root is available"))
            return false;
        const std::filesystem::path source = fixture.Path("downloads/tri.gltf");
        const std::filesystem::path shared = fixture.Path("output/imports");
        WriteModel(source, "1");

        // What an earlier version left: cooked files in the shared folder, registries that name no folder.
        AssetRegistry maker;
        maker.SetCookedArtifactBasePath(fixture.Path("maker"));
        const GltfImportResult made = GltfImporter::Import(source, maker);
        if (!Check(made.Succeeded, "the fixture model imports: " + made.Error))
            return false;
        AssetRegistry old;
        std::error_code error;
        std::filesystem::create_directories(shared / "gltf", error);
        std::filesystem::create_directories(shared / "textures", error);
        for (AssetMetadata asset : maker.GetAssets())
        {
            const bool mesh = asset.Type == AssetType::Mesh;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(fixture.Path("maker"), error))
                if (entry.path().filename().string().starts_with(std::to_string(asset.Handle)))
                    std::filesystem::copy_file(entry.path(), shared / (mesh ? "gltf" : "textures") / entry.path().filename(),
                        std::filesystem::copy_options::overwrite_existing, error);
            asset.CookedRoot.clear();
            old.RegisterAsset(asset);
        }
        const std::filesystem::path one = fixture.Path("one"), two = fixture.Path("two"), three = fixture.Path("three");
        bool passed = Check(SaveProject(one, old, {}) && SaveProject(two, old, {}) && SaveProject(three, old, {}),
            "three projects of the earlier version use the same files");
        const FolderBytes sharedBefore = ReadFolder(shared);
        const FolderBytes twoBefore = ReadFolder(two);

        const auto open = [&](const std::filesystem::path& root, AssetRegistry& registry, std::vector<std::string>& notes)
        {
            FabProjectState state;
            std::string problem;
            if (!LoadFabProjectState(root, "game.spiralproject", {}, state, problem))
                return Check(false, "a project of the earlier version opens: " + problem);
            if (GltfImporter::AdoptSharedImports(state.Registry, {}, notes))
                state.Registry.SaveToFile(root / "Assets/assets.spiralassets");
            return registry.LoadFromFile(root / "Assets/assets.spiralassets");
        };
        AssetRegistry first;
        std::vector<std::string> notes;
        passed &= Check(open(one, first, notes) && notes.empty(), "opening asks and says nothing" + (notes.empty() ? "" : ": " + notes[0]));
        passed &= Check(ReadFolder(shared) == sharedBefore && ReadFolder(two) == twoBefore,
            "opening one project changes neither the shared files nor another project");
        const FolderBytes oneAfter = ReadFolder(one);
        AssetRegistry firstAgain;
        passed &= Check(open(one, firstAgain, notes) && ReadFolder(one) == oneAfter, "a second opening changes nothing");

        // An earlier Editor imports into the shared folder again: nobody else notices.
        MeshArtifact mesh;
        std::string problem;
        const std::filesystem::path sharedMesh = shared / "gltf" / (std::to_string(made.MeshAsset) + ".spiralmesh");
        passed &= Check(LoadMeshArtifact(sharedMesh, mesh, problem), "the shared model loads");
        for (MeshArtifactVertex& vertex : mesh.Vertices)
            vertex.Position[0] *= 7.0f;
        passed &= Check(StoreMeshArtifact(sharedMesh, mesh, problem) && ModelSize(first, made.MeshAsset) == 1.0f
            && ResolvedTextures(first) == 1, "an opened project no longer depends on the shared folder");
        // The oldest files: a texture name without its format, a model without the converter's mark.
        for (const AssetMetadata& asset : old.GetAssets())
            if (asset.Type == AssetType::Texture)
                std::filesystem::rename(shared / "textures" / (std::to_string(asset.Handle) + ".rgba-fallback.spiraltexture"),
                    shared / "textures" / (std::to_string(asset.Handle) + ".spiraltexture"), error);
        std::filesystem::remove(std::filesystem::path(sharedMesh).concat(".converted"), error);
        AssetRegistry second;
        passed &= Check(open(two, second, notes) && ModelSize(second, made.MeshAsset) == 7.0f && ResolvedTextures(second) == 1,
            "a project that was not opened yet shows what it showed before");
        const GltfImportResult beside = GltfImporter::Import(source, second);
        passed &= Check(beside.Succeeded && beside.MeshAsset != made.MeshAsset && ModelSize(second, made.MeshAsset) == 7.0f,
            "a model of the earliest importer is still left as it is: " + beside.Error);

        // The shared folder is gone: the source brings the model back; without it the project still opens.
        std::filesystem::remove_all(shared, error);
        WriteModel(source, "2");
        const std::filesystem::path four = fixture.Path("four");
        std::filesystem::copy(three, four, std::filesystem::copy_options::recursive, error);
        AssetRegistry third;
        passed &= Check(open(three, third, notes) && ModelSize(third, made.MeshAsset) == 2.0f && ResolvedTextures(third) == 1
            && notes.size() == 1 && Contains(notes[0], "imported again"), "a missing model comes back from its source, and the user is told");
        std::filesystem::remove_all(source.parent_path(), error);
        const FolderBytes fourBefore = ReadFolder(four);
        AssetRegistry fourth;
        notes.clear();
        passed &= Check(open(four, fourth, notes) && fourth.Contains(made.MeshAsset) && ReadFolder(four) == fourBefore
            && notes.size() == 1 && Contains(notes[0], "missing"), "without the source the project opens unchanged, and the user is told");
        return passed;
    }

    bool TestInterruptedImportsLeaveTheProjectAsItWas()
    {
        ScopedFixture fixture;
        if (!Check(fixture.IsReady() && fixture.EnterAsWorkingDirectory(), "fixture root is available"))
            return false;
        const std::filesystem::path source = fixture.Path("downloads/tri.gltf");
        const std::filesystem::path clean = fixture.Path("clean");
        WriteModel(source, "1");
        AssetRegistry registry;
        registry.SetCookedArtifactBasePath(clean / "Assets");
        const GltfImportResult first = GltfImporter::Import(source, registry);
        bool passed = Check(first.Succeeded && SaveProject(clean, registry, {}), "the project is made: " + first.Error);
        const FolderBytes before = ReadFolder(clean);
        WriteModel(source, "3");

        std::vector<std::string> steps;
        const auto reimport = [&](const std::filesystem::path& root, AssetRegistry& target, size_t stopAt, ProjectCommitHookAction action)
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
            std::filesystem::copy(clean, root, std::filesystem::copy_options::recursive, error);
            target.LoadFromFile(root / "Assets/assets.spiralassets");
            size_t index = 0;
            return GltfImporter::Import(source, target, {}, [&](std::string_view step)
            {
                if (stopAt == std::string::npos)
                    steps.emplace_back(step);
                return index++ == stopAt ? action : ProjectCommitHookAction::Continue;
            });
        };
        AssetRegistry all;
        passed &= Check(reimport(fixture.Path("all"), all, std::string::npos, {}).Succeeded && steps.size() >= 5
            && ModelSize(all, first.MeshAsset) == 3.0f, "a reimport that nothing stops goes through all its steps");

        for (size_t stop = 0; stop < steps.size(); ++stop)
        {
            const std::filesystem::path root = fixture.Path("stopped");
            const std::string label = " (step " + std::to_string(stop) + ", " + steps[stop] + ")";
            AssetRegistry target;
            // After the files are in place a failure has nothing left to undo.
            if (steps[stop] != "registry")
            {
                const GltfImportResult failed = reimport(root, target, stop, ProjectCommitHookAction::Fail);
                passed &= Check(!failed.Succeeded && !failed.Error.empty() && ModelSize(target, first.MeshAsset) == 1.0f
                    && ResolvedTextures(target) == 1, "after a failure the project shows the old model and its texture" + label);
                passed &= Check(ReadFolder(root) == before, "a failure leaves every file as it was" + label);
            }

            passed &= Check(!reimport(root, target, stop, ProjectCommitHookAction::SimulateCrash).Succeeded, "the import dies" + label);
            AssetRegistry reopened;
            passed &= Check(reopened.LoadFromFile(root / "Assets/assets.spiralassets") && ModelSize(reopened, first.MeshAsset) == 1.0f
                && ResolvedTextures(reopened) == 1, "after a kill the project shows the old model and its texture" + label);
            // What opening the project does, and for finished files that no registry names, what the next save does.
            RemoveLocalImportLeftovers(reopened, steps[stop] == "registry"
                ? LocalImportLeftovers::Unnamed : LocalImportLeftovers::Interrupted);
            passed &= Check(ReadFolder(root) == before, "after a kill nothing is left behind" + label);
            const GltfImportResult retried = GltfImporter::Import(source, reopened);
            passed &= Check(retried.Succeeded && ModelSize(reopened, first.MeshAsset) == 3.0f, "the import works the next time" + label);
        }

        // A real refusal of the disk: a file stands where the folder belongs.
        const std::filesystem::path blocked = fixture.Path("blocked");
        AssetRegistry empty;
        empty.SetCookedArtifactBasePath(blocked / "Assets");
        WriteText(blocked / "Assets/imports", "in the way");
        const FolderBytes blockedBefore = ReadFolder(blocked);
        const GltfImportResult refused = GltfImporter::Import(source, empty);
        passed &= Check(!refused.Succeeded && !refused.Error.empty() && empty.GetAssets().empty()
            && ReadFolder(blocked) == blockedBefore, "a folder that cannot be made fails the import and changes nothing");
        return passed;
    }

    // Two Editors with one project: what one of them shows stays on disk while it runs.
    bool TestSavingRemovesOnlyImportsNobodyUses()
    {
        ScopedFixture fixture;
        if (!Check(fixture.IsReady() && fixture.EnterAsWorkingDirectory(), "fixture root is available"))
            return false;
        const std::filesystem::path source = fixture.Path("downloads/tri.gltf");
        AssetRegistry other;
        other.SetCookedArtifactBasePath(fixture.Path("Assets"));
        WriteModel(source, "1");
        const GltfImportResult first = GltfImporter::Import(source, other);
        AssetRegistry saved = other;
        WriteModel(source, "3");
        const GltfImportResult second = GltfImporter::Import(source, saved);
        bool passed = Check(first.Succeeded && second.Succeeded && first.CookedPath != second.CookedPath
            && WriteText(fixture.Path("Assets/imports/notes/mine.txt"), "the user's"), "two imports of one model");
        {
            const std::vector<NativeFile> held = HoldLocalImports(other);
            RemoveLocalImportLeftovers(saved, LocalImportLeftovers::Unnamed);
            passed &= Check(ModelSize(other, first.MeshAsset) == 1.0f && ResolvedTextures(other) == 1,
                "a replaced import stays complete while another Editor shows it");
        }
#if !defined(_WIN32)
        // Another process holds it, then dies without releasing anything.
        int ready[2] {};
        if (!Check(::pipe(ready) == 0, "a pipe for the other process"))
            return false;
        const pid_t pid = ::fork();
        if (pid == 0)
        {
            const std::vector<NativeFile> held = HoldLocalImports(other);
            const char byte = held.empty() ? 'n' : 'y';
            if (::write(ready[1], &byte, 1) == 1)
                for (;;)
                    ::pause();
            ::_exit(1);
        }
        ::close(ready[1]);
        char byte = 0;
        passed &= Check(pid > 0 && ::read(ready[0], &byte, 1) == 1 && byte == 'y', "another process holds the import");
        ::close(ready[0]);
        RemoveLocalImportLeftovers(saved, LocalImportLeftovers::Unnamed);
        passed &= Check(ModelSize(other, first.MeshAsset) == 1.0f && ResolvedTextures(other) == 1,
            "a replaced import stays complete while another process holds it");
        if (pid > 0)
        {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, nullptr, 0);
        }
#endif
        RemoveLocalImportLeftovers(saved, LocalImportLeftovers::Unnamed);
        passed &= Check(!std::filesystem::exists(first.CookedPath.parent_path().parent_path())
            && ModelSize(saved, first.MeshAsset) == 3.0f && ResolvedTextures(saved) == 1
            && ReadText(fixture.Path("Assets/imports/notes/mine.txt")) == "the user's",
            "then it is removed; the import in use and the user's own files stay");
        return passed;
    }

    bool TestMeshAndTextureArtifactsRejectDeclaredCountsTheFileCannotSupply()
    {
        ScopedFixture fixture;
        return Check(fixture.IsReady(), "fixture root is available") && ArtifactsRejectUnsatisfiableCounts(fixture);
    }

    bool TestMeshAndTextureArtifactStoresPublishAtomicallyAcrossProcesses()
    {
        ScopedFixture fixture;
        return Check(fixture.IsReady(), "fixture root is available") && ArtifactStoresPublishAtomically(fixture);
    }

    bool TestMaterialAssetSavesNonFiniteAndPreciseValuesRoundTripExactly()
    {
        ScopedFixture fixture;
        return Check(fixture.IsReady(), "fixture root is available") && MaterialRoundTripsExactly(fixture);
    }

    // Behavior: materials, project manifests and cooked meshes read back the subnormal values they
    // save, whatever the system's streams do with them, and a material that would not load is refused.
    // Oracle: bit equality with the saved value.
    bool TestProjectTextFilesHoldEveryValueOnEverySystem()
    {
        constexpr float tiny = 1.0e-39f;
        const SpiralTests::ForeignStreamLocale foreign;
        ScopedFixture fixture;
        bool passed = Check(fixture.IsReady(), "fixture root is available");
        std::string error;

        MaterialAsset material;
        material.Name = "ends\x1a" "here";
        material.BaseColor.X = tiny;
        material.Metallic = std::numeric_limits<float>::denorm_min();
        material.SmoothTerminator = -tiny;
        const std::filesystem::path materialPath = fixture.Path("tiny.spiralmat");
        MaterialAsset loadedMaterial;
        passed &= Check(material.SaveToFile(materialPath) && MaterialAsset::LoadFromFile(materialPath, loadedMaterial)
            && loadedMaterial.Name == material.Name && loadedMaterial.BaseColor.X == material.BaseColor.X
            && loadedMaterial.Metallic == material.Metallic && loadedMaterial.SmoothTerminator == material.SmoothTerminator,
            "a material with subnormal values reloads exactly");
        const std::string lastGood = ReadText(materialPath);
        material.Name = "two\nlines";
        passed &= Check(!material.SaveToFile(materialPath) && ReadText(materialPath) == lastGood,
            "a material name with a line break is refused and the last good file stays");

        ProjectManifest manifest;
        manifest.ScenePath = "a.scene";
        manifest.AssetRegistryPath = "a.spiralassets";
        manifest.ColorPipelineSettings.ManualExposureEV100 = std::numeric_limits<double>::denorm_min();
        manifest.ColorPipelineSettings.ExposureCompensation = -1.0e-310;
        std::string bytes;
        ProjectManifest loadedManifest;
        passed &= Check(SerializeProjectManifest(manifest, bytes, error) && DeserializeProjectManifest(bytes, loadedManifest, error)
            && loadedManifest.ColorPipelineSettings.ManualExposureEV100 == manifest.ColorPipelineSettings.ManualExposureEV100
            && loadedManifest.ColorPipelineSettings.ExposureCompensation == manifest.ColorPipelineSettings.ExposureCompensation,
            "a manifest with subnormal values reloads exactly: " + error);

        MeshArtifact mesh = MakeMesh("tiny");
        mesh.Vertices[0].UV[0] = tiny;
        mesh.Vertices[1].Position[1] = -tiny;
        const std::filesystem::path meshPath = fixture.Path("tiny.spiralmesh");
        MeshArtifact loadedMesh;
        passed &= Check(StoreMeshArtifact(meshPath, mesh, error) && LoadMeshArtifact(meshPath, loadedMesh, error)
            && loadedMesh.Vertices.size() == mesh.Vertices.size()
            && loadedMesh.Vertices[0].UV[0] == mesh.Vertices[0].UV[0]
            && loadedMesh.Vertices[1].Position[1] == mesh.Vertices[1].Position[1],
            "a cooked mesh with subnormal values reloads exactly: " + error);
        return passed;
    }
}
