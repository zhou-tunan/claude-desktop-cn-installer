#pragma once
#include "common.h"
#include "agent.h"

namespace cdi {

enum class Stage {
    Idle = 0,
    Check,
    Manifest,
    DownloadMsix,
    VerifyMsix,
    ParseMsix,
    InstallMsix,
    ResolveKernel,
    DownloadKernel,
    DeployKernel,
    Finalize,
    Done,
    Failed,
    Cancelled
};

const wchar_t* StageName(Stage stage);

struct ProgressInfo {
    Stage stage;
    int overall;
    int stagePercent;
    std::wstring title;
    std::wstring detail;
    uint64_t done;
    uint64_t total;
    double speed;
    double eta;

    ProgressInfo()
        : stage(Stage::Idle), overall(0), stagePercent(0), done(0), total(0),
          speed(0), eta(-1) {}
};

struct InstallOptions {
    std::wstring proxy;
    std::wstring localMsix;
    std::wstring localKernel;
    bool forceLatest;
    bool createShortcut;
    bool launchAfter;
    bool repairAgentOnly;
    bool downloadOnly;
    bool allUsers;
    bool allowUntrustedLocalMsix;
    std::atomic<bool>* cancel;

    InstallOptions()
        : forceLatest(true), createShortcut(true), launchAfter(false),
          repairAgentOnly(false), downloadOnly(false), allUsers(false),
          allowUntrustedLocalMsix(false), cancel(NULL) {}
};

struct InstallSummary {
    bool desktopInstalled;
    bool desktopUpdated;
    bool kernelInstalled;
    bool forceMode;
    bool fellBack;
    std::wstring desktopVersion;
    std::wstring pinnedVersion;
    std::wstring latestVersion;
    std::wstring deployedVersion;
    std::wstring checksum;
    std::wstring kernelPath;
    std::wstring msixPath;
    std::wstring packageFamilyName;
    std::wstring aumid;
    std::wstring shortcutPath;
    std::wstring source;

    InstallSummary()
        : desktopInstalled(false), desktopUpdated(false), kernelInstalled(false),
          forceMode(false), fellBack(false) {}
};

typedef void (*ProgressCallback)(const ProgressInfo& info, void* user);

struct InstallCallbacks {
    ProgressCallback progress;
    void* user;
    InstallCallbacks() : progress(NULL), user(NULL) {}
};

bool RunInstall(const InstallOptions& options, const InstallCallbacks& callbacks,
                InstallSummary& summary, std::wstring& error);

} // namespace cdi
