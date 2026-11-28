#pragma once

#include <PermissionsPanel/PermissionsPanel.h>

#include <string>
#include <vector>

// The macOS privacy grants (TCC) Rudder asks for, through PondDev's
// PermissionsPanel. Windows has none: every check reports the grant in force.
namespace rudder::permissions
{
// Every grant, in the order the Permissions… panel lists them.
const std::vector<pond::permissions::Info>& getRudderGrants();

pond::PermissionsPanelSettings
    makePermissionsPanelSettings(const pond::PermissionsPanelColours& colours);

bool isAccessibilityTrusted();
void openAccessibilitySettings();

// Whether this platform keeps privacy grants that can be reset (macOS only).
bool canResetPermissions();

// The unlock overlay's Reset permissions: tccutil reset All for Rudder, then
// macOS's Accessibility prompt and its Settings pane, so the list holds
// Rudder again, signed as this binary. False, with tccutil's words in
// `error`, if the reset failed.
bool resetAllPermissionsAndAskForAccessibility(std::string& error);

// Quits, and a waiter opens Rudder.app again once this process has gone, so
// grants given since launch take effect.
void relaunchRudder();

// `Rudder --reset-permissions [service]`: tccutil reset <service> (All when
// left out) for Rudder's bundle id. The exit code for main.
int resetPermissionsFromCommandLine(const std::vector<std::string>& arguments);
} // namespace rudder::permissions
