#pragma once
#include "common.h"
#include "net.h"

namespace cdi {

struct KernelManifest {
    bool valid;
    std::wstring version;       // pinned version P
    std::wstring checksum;      // zst checksum C (64 hex)
    uint64_t compressedSize;
    std::wstring binaryName;
    KernelManifest() : valid(false), compressedSize(0) {}
};

struct KernelPlan {
    std::wstring pinnedVersion;
    std::wstring pinnedChecksum;
    std::wstring latestVersion;
    std::wstring platform;      // win32-x64 / win32-arm64
    bool forceLatest;
    KernelPlan() : forceLatest(true) {}
};

struct KernelInstallResult {
    bool ok;
    bool forceMode;
    bool fellBack;
    std::wstring pinnedVersion;
    std::wstring latestVersion;
    std::wstring deployedVersion;
    std::wstring checksum;
    std::wstring targetPath;
    std::wstring source;
    std::wstring error;
    uint64_t bytes;
    KernelInstallResult() : ok(false), forceMode(false), fellBack(false), bytes(0) {}
};

std::wstring GetNativeArch(); // x64 or arm64
std::wstring ArchPlatformKey(const std::wstring& arch); // win32-x64 / win32-arm64

bool ParseKernelManifestFromAsar(const std::vector<byte>& asar, const std::wstring& platform,
                                 KernelManifest& out, std::wstring& error);

std::wstring GetLatestKernelVersion(const std::wstring& platform, const std::wstring& proxy,
                                    std::atomic<bool>* cancel, std::wstring& error);

bool InstallKernel(const KernelPlan& plan, const std::wstring& packageFamilyName,
                   const std::wstring& cacheDir, const std::wstring& proxy,
                   DownloadProgressFn progress, void* user, std::atomic<bool>* cancel,
                   KernelInstallResult& result);

bool RestorePinnedKernel(const KernelPlan& plan, const std::wstring& packageFamilyName,
                         const std::wstring& cacheDir, const std::wstring& proxy,
                         std::atomic<bool>* cancel, KernelInstallResult& result);

bool DownloadKernelBinaries(const KernelPlan& plan, const std::wstring& cacheDir,
                            const std::wstring& proxy, DownloadProgressFn progress, void* user,
                            std::atomic<bool>* cancel, std::wstring& pinnedPath,
                            std::wstring& deployPath, std::wstring& error);

std::wstring FindClaudeUserDataDir(const std::wstring& packageFamilyName);
int CompareVersions(const std::wstring& a, const std::wstring& b);
std::wstring FetchGithubKernelSha256(const std::wstring& version, const std::wstring& platform,
                                     const std::wstring& proxy, std::atomic<bool>* cancel);

} // namespace cdi
