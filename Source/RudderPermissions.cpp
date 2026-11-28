#include "RudderPermissions.h"

#include <eacp/Core/App/App.h>
#include <eacp/Core/Platform/Platform.h>

#include <cstdio>

namespace rudder::permissions
{
using pond::permissions::Info;
using pond::permissions::Kind;
namespace pondPlatform = pond::permissions::platform;

namespace
{
constexpr auto exitSucceeded = 0;
constexpr auto exitFailed = 1;
constexpr auto relaunchScriptName = "rudder-relaunch";
constexpr auto everyService = "All";
} // namespace

const std::vector<Info>& getRudderGrants()
{
    static const auto grants = std::vector<Info> {
        {Kind::accessibility,
         "Accessibility",
         "Lists and raises other apps' windows; takes keys while the panel is up.",
         "Accessibility",
         true,
         true},
        {Kind::screenRecording,
         "Screen Recording",
         "Window previews: a still image of the selected window behind the panel.",
         "Screen & System Audio Recording",
         true,
         true},
    };

    return grants;
}

pond::PermissionsPanelSettings
    makePermissionsPanelSettings(const pond::PermissionsPanelColours& colours)
{
    return {"Rudder",
            getRudderGrants(),
            {"Rudder needs Accessibility to switch to other apps' windows,",
             "and Screen Recording to show a preview image of the selected one."},
            "Rudder quits and opens again at once; settings and favourites are kept.",
            "Helvetica Neue",
            colours};
}

bool isAccessibilityTrusted()
{
    return pondPlatform::check(Kind::accessibility) == pond::permissions::Status::granted;
}

void openAccessibilitySettings()
{
    pondPlatform::openSettings(Kind::accessibility);
}

bool canResetPermissions()
{
    return eacp::Platform::isMac();
}

bool resetAllPermissionsAndAskForAccessibility(std::string& error)
{
    const auto isReset = pondPlatform::reset(everyService, error);

    pondPlatform::request(Kind::accessibility, false, [] {});
    openAccessibilitySettings();
    return isReset;
}

void relaunchRudder()
{
    if (pondPlatform::startRelaunchAfterExit(relaunchScriptName))
        eacp::Apps::quit();
}

int resetPermissionsFromCommandLine(const std::vector<std::string>& arguments)
{
    const auto service = arguments.empty() ? std::string {everyService} : arguments.front();
    auto error = std::string {};

    if (!pondPlatform::reset(service, error))
    {
        std::fprintf(stderr, "Rudder: reset failed: %s\n", error.c_str());
        return exitFailed;
    }

    std::printf("reset %s for %s\n", service.c_str(), pondPlatform::bundleIdentifier().c_str());
    return exitSucceeded;
}
} // namespace rudder::permissions
