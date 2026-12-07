#include "BackStack.h"
#include "CaptureGate.h"
#include "Favourites.h"
#include "Focus.h"
#include "HotKeys.h"
#include "Frecency.h"
#include "ClosingContexts.h"
#include "CycleGesture.h"
#include "LearnedPickStore.h"
#include "ContextServer.h"
#include "Icon.h"
#include "Keybinding.h"
#include "ListedRows.h"
#include "MaterialsRequests.h"
#include "Mru.h"
#include "PanelDump.h"
#include "PanelFrame.h"
#include "PanelView.h"
#include "Platform.h"
#include "Providers.h"
#include "QuickWindow.h"
#include "Ranking.h"
#include "RenamedAppIds.h"
#include "Renames.h"
#include "RudderPermissions.h"
#include "Slots.h"
#include "Web.h"

#include <eacp/Core/App/LoginItem.h>
#include <eacp/Core/Utils/Environment.h>
#include <eacp/Core/Utils/Strings.h>
#include <eacp/UI/UI.h>
#include <emberstore/AppDatabase.h>
#include <emberstore/FileWatcher.h>
#include <PondApp/DataDirectory.h>
#include <PondApp/SingleInstance.h>
#include <PondCrashReports/CrashReports.h>
#include <PondVersion.h>
#include <SessionLog/EventLine.h>
#include <SessionLog/SessionLog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace eacp;
using namespace Graphics;
using namespace rudder;

namespace
{
constexpr auto monotonicMillisecondsWrap = 100000LL;
constexpr auto millisecondsPerSecond = 1000LL;
// How long a provider takes to draw the context a preview switched it to.
constexpr auto contextSwitchRedrawMs = 150;
// How long after the summon hotkey a key carrying the hotkey's modifiers is
// taken as typed before those modifiers were released.
constexpr auto summonModifiersReleaseSeconds = 1.0;

constexpr auto sessionLogsToKeep = std::size_t {50};

FILE* openLogFile()
{
    auto directory =
        pondapp::getPondAppDataDirectory("Rudder") / "logs";
    auto error = std::error_code {};
    std::filesystem::create_directories(directory, error);
    sessionlog::deleteOldSessionLogs(directory.string(), sessionLogsToKeep);

    auto logFile = sessionlog::getSessionLogPath(directory.string(), FrecencyStore::nowMs());
    auto* file = std::fopen(logFile.c_str(), "a");

    if (file != nullptr)
        std::setvbuf(file, nullptr, _IOLBF, BUFSIZ);

    return file;
}

std::string formatWallClockTime()
{
    using namespace std::chrono;
    auto now = system_clock::now();
    auto seconds = system_clock::to_time_t(now);
    auto milliseconds =
        duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count()
        % millisecondsPerSecond;

    auto local = std::tm {};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif

    char text[32];
    std::snprintf(text,
                  sizeof(text),
                  "%02d:%02d:%02d.%03lld",
                  local.tm_hour,
                  local.tm_min,
                  local.tm_sec,
                  (long long) milliseconds);
    return text;
}

// Always appends to this launch's session log; RUDDER_LOG=1 mirrors each line to stderr.
void writeLogLine(const std::string& message)
{
    static auto mutex = std::mutex {};
    static auto* file = openLogFile();
    static const auto mirrorToStandardError = std::getenv("RUDDER_LOG") != nullptr;

    using namespace std::chrono;
    auto monotonic =
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch());
    auto line = formatWallClockTime() + " [rudder "
                + std::to_string(monotonic.count() % monotonicMillisecondsWrap)
                + "] " + message + "\n";

    auto lock = std::lock_guard {mutex};

    if (file != nullptr)
        std::fputs(line.c_str(), file);

    if (mirrorToStandardError)
        std::fputs(line.c_str(), stderr);
}

void logEvent(std::string_view event, std::initializer_list<sessionlog::Field> fields = {})
{
    writeLogLine(sessionlog::formatEventLine(event, fields));
}

void logSwitcherModeChange(bool isNormalMode)
{
    logEvent("switcher.mode", {{"mode", isNormalMode ? "normal" : "insert"}});
}

void logPlatformMessage(const char* message)
{
    logEvent("platform.log", {{"text", message}});
}

// Stores rewritten from apps' old bundle ids this launch, logged once logging runs.
std::vector<std::filesystem::path>& getFilesWithRenamedAppIds()
{
    static auto files = std::vector<std::filesystem::path> {};
    return files;
}

std::filesystem::path getFavouritesFilePath()
{
    return std::filesystem::path {eacp::FilePath::homeDirectory().str()} / ".config"
           / "rudder.json";
}

void replaceRenamedAppIdsInStores()
{
    const auto directory = emberstore::appDataDirectory("pond", "Rudder").str();
    auto files = listJsonFiles(directory);
    files.push_back(getFavouritesFilePath());
    getFilesWithRenamedAppIds() = replaceRenamedAppIdsInFiles(files, getRenamedPondAppIds());
}

pondapp::SingleInstance& getRunningInstanceClaim()
{
    static auto claim = pondapp::SingleInstance {"audio.pond.rudder"};
    return claim;
}

std::optional<std::filesystem::path> getPanelDumpDirectory()
{
    if (auto* directory = std::getenv("RUDDER_DUMP_DIR"))
        return std::filesystem::path {directory};

    return std::nullopt;
}

bool doesChordHaveModifiers(const Chord& chord)
{
    return chord.control || chord.option || chord.shift || chord.command;
}

HeldModifiers heldModifiersOf(const ModifierKeys& modifiers)
{
    return {modifiers.control, modifiers.alt, modifiers.shift, modifiers.command};
}
} // namespace

// One showing of the switcher, from summon to pick or cancel.
struct SwitcherVisit
{
    std::int64_t openedAtMs = 0;
    int queryEdits = 0;
    int highlightMoves = 0;
};

struct RudderApp
{
    RudderApp()
    {
        Apps::setDockIconVisible(false);

        if (!Apps::isLaunchAtLogin())
            Apps::setLaunchAtLogin(true);

        quick_window::setLogger(logPlatformMessage);
        platform::setLogger(logPlatformMessage);
        logEvent("app.launch", {{"version", pond::getVersionString()}});

        for (const auto& file: getFilesWithRenamedAppIds())
            logEvent("app.migrate-app-ids", {{"file", file.string()}});

        // Opening Rudder.app again while it runs (Finder, Spotlight) arrives
        // as a reopen: summon the panel. quick_window swallows the reopens its
        // own activation escalation causes.
        quick_window::installReopenHandler(
            [this]
            {
                logEvent("app.reopen");
                reveal(false, "reopen");
            });

        getRunningInstanceClaim().setSecondLaunchHandler(
            [this](const std::vector<std::string>&)
            {
                logEvent("app.second-launch");
                reveal(false, "second-launch");
            });

        bindPanel();
        loadFavourites();
        watchInstalledApps();
        loadKeybindings();
        registerHotKeys();
        observeWorkspace();

        tray.setTemplateRendering(true);
        tray.setIcon(loadTrayIcon());
        tray.setTooltip("Rudder");
        tray.setMenu(createTrayMenu());

        window.setVisible(false);
        window.events.onActivationChanged = [this](bool isKey)
        { onPanelActivationChanged(isKey); };

        // Prime the history with where the user is now, and render every
        // running app's icon up front so the first summon has nothing to do.
        if (auto front = platform::frontmostApp(); !front.id.empty())
            backStack.record(front.id);

        for (auto& app: platform::runningApps())
            platform::appIcon(app);

        publishSettings();
        serveContexts();

        // As Tamby does: a launch without the grant opens the pane for it.
        if (!permissions::isAccessibilityTrusted())
            permissions::openAccessibilitySettings();

        platform::announceStarted();
        probeIfAsked();
    }

    ~RudderApp() { platform::observeWorkspace({}); }

    // --- Wiring ---------------------------------------------------------------

    void bindPanel()
    {
        panel.iconFor = [this](const std::string& appId) -> const Image&
        {
            if (auto app = findRunning(appId))
                return platform::appIcon(*app);

            if (auto found = installedPaths.find(appId); found != installedPaths.end())
                return platform::bundleIcon(appId, found->second);

            // The web row, asked for by its id: the browser it opens in.
            if (appId.starts_with("web:"))
            {
                auto handler =
                    platform::handlerFor("https://example.com", favourites.browser);
                return handler.empty() ? noIcon : platform::bundleIcon(appId, handler);
            }

            // A url or path favourite, asked for by its row id: the icon of
            // what it opens in, or of the file itself.
            for (auto& item: allItems)
            {
                if (item.id != appId || item.kind != "favourite")
                    continue;

                if (!item.path.empty())
                    return platform::bundleIcon(appId, item.path);

                auto handler = platform::handlerFor(
                    item.url, browserFor(item.openWith, favourites.browser));

                if (!handler.empty())
                    return platform::bundleIcon(appId, handler);
            }

            return noIcon;
        };

        panel.onQueryChange = [this](const std::string& text) { setQuery(text); };

        // Latency trace: hotkey to the first frame on screen, and
        // each key event (by its OS timestamp) to the frame that shows it.
        panel.onFrame = [this]
        {
            if (pendingPreview)
            {
                auto item = *std::exchange(pendingPreview, std::nullopt);
                Threads::callAsync([this, item] { previewNow(item); });
            }

            auto now = uptime();

            if (hotkeyTime > 0.0)
            {
                logEvent("latency.summon-to-frame", {{"ms", millis(now - hotkeyTime)}});
                hotkeyTime = 0.0;
                snapshotIfAsked();
            }

            if (panel.lastKeyTime > 0.0)
            {
                logEvent("latency.key-to-frame", {{"ms", millis(now - panel.lastKeyTime)}});
                panel.lastKeyTime = 0.0;
            }
        };
        panel.onMove = [this](int delta) { moveSelection(delta); };
        panel.onSearchModeChange = logSwitcherModeChange;
        panel.onAccept = [this]
        { Threads::callAsync([this] { activateSelection("enter"); }); };
        panel.onCycleChord = [this] { pressCycleHotKey(); };
        panel.onReverseCycleChord = [this]
        {
            performCycleStep(cycleGesture.pressReverseCycleChord(panelVisible),
                             "cycle-key");
        };
        panel.onChoose = [this](int index)
        {
            if (index < 0 || index >= (int) filtered.size())
                return;

            auto chosen = filtered[(std::size_t) index];
            Threads::callAsync([this, chosen, index] { pickItem(chosen, "click", index); });
        };
        panel.onQuitSelected = [this] { Threads::callAsync([this] { quitSelected(); }); };
        panel.onToggleFavourite = [this]
        { Threads::callAsync([this] { toggleFavouriteSelected(); }); };
        panel.onRenameStart = [this] { return renamableSelection(); };
        panel.onRename = [this](const std::string& name)
        { Threads::callAsync([this, name] { renameSelected(name); }); };

        panel.onCancel = [this]
        {
            Threads::callAsync([this] { cancel("esc"); });
        };

        bindSettingsPage();

        panel.onFrameDrag = [this](FrameDrag phase, std::uint8_t edges, Point at)
        { onFrameDrag(phase, edges, at); };
    }

    void bindSettingsPage()
    {
        // While a chord is recorded the old ones must not fire -- pressing
        // ⌥Space to rebind it would otherwise close the panel.
        panel.onCaptureStart = [this]
        {
            logEvent("settings.chord-capture.start");
            setCapturing(true);
        };
        panel.onCaptureEnd = [this](const std::string& action, const std::string& chord)
        {
            settingsError.clear();
            logEvent("settings.chord-capture.end", {{"action", action}, {"chord", chord}});

            if (!chord.empty())
                setBinding(action, chord);

            setCapturing(false);
            publishSettings();
        };

        panel.onRequestAccessibility = [] { permissions::openAccessibilitySettings(); };

        // A stale grant (on in the list, pinned to an old signature) never
        // turns into trust: forget it and ask again. The gate keeps polling.
        panel.setPermissionsResettable(permissions::canResetPermissions());
        panel.onResetPermissions = []
        {
            auto error = std::string {};
            auto isReset = permissions::resetAllPermissionsAndAskForAccessibility(error);
            logEvent("settings.reset-permissions", {{"reset", isReset}, {"error", error}});
        };

        // Starting the drag opens the pane, so the list is there to drop on.
        panel.onUnlockDrag = [this]
        {
            pond::permissions::platform::startAppDrag(panel);
            permissions::openAccessibilitySettings();
        };

        panel.onRelaunch = []
        {
            logEvent("permissions.relaunch");
            permissions::relaunchRudder();
        };

        panel.onCloseSettings = [this]
        {
            settingsError.clear();
            panel.reset(false);
            publishSettings();
            publishResults();
        };
    }

    // Borderless, rounded, above everything and on every Space. Built once at
    // startup and kept hidden, so a summon is only show + focus.
    static WindowOptions panelWindowOptions()
    {
        auto options = WindowOptions();

        options.width = (int) panelDefaultWidth;
        options.height = (int) panelDefaultHeight;
        options.isPrimary = false;

        // NonactivatingPanel is NOT honored: the mask only works on a real
        // NSPanel and eacp builds an NSWindow, so reveal() activates instead.
        options.flags = {WindowFlags::Borderless};
        options.cornerRadius = 14.f;

        options.alwaysOnTop = true;
        options.visibleOnAllWorkspaces = true;
        // So setVisible() only orderFronts; activating is reveal()'s job.
        options.showInactive = true;

        return options;
    }

    Menu createTrayMenu()
    {
        auto menu = Menu();
        menu.add(MenuItem::withAction("Open Rudder", [this] { reveal(false, "tray"); }));
        menu.add(MenuItem::withAction("Settings…", [this] { reveal(true, "tray"); }));

        if (permissions::canResetPermissions())
        {
            menu.add(MenuItem::withAction("Permissions…", [this] { revealPermissions(false); }));
            menu.add(MenuItem::withAction("Reset all permissions…",
                                          [this] { revealPermissions(true); }));
        }

        menu.addSeparator();
        menu.add(MenuItem::withAction("Quit Rudder", [] { Apps::quit(); }));
        return menu;
    }

    // Over the settings page, so closing the panel leaves the user in settings.
    void revealPermissions(bool confirmReset)
    {
        reveal(true, confirmReset ? "tray-reset-permissions" : "tray-permissions");
        panel.showPermissions(confirmReset);
    }

    // --- Hotkeys --------------------------------------------------------------

    void loadKeybindings()
    {
        if (auto stored = settingsStore.get(keybindingsDoc))
            bindings = *stored;

        addMissingSlotChords(bindings);
    }

    void registerHotKeys()
    {
        summonKey.reset();
        backKey.reset();
        cycleKey.reset();
        slotHotKeys.unregisterChords();

        if (capturing)
            return;

        for (auto* text: {&bindings.summon, &bindings.back, &bindings.cycle})
            if (auto chord = parseChord(*text);
                chord
                && !GlobalHotKey::isAvailable(getModifierKeysForChord(*chord),
                                              *keyCodeFor(chord->key)))
                logEvent("settings.hotkey-clash", {{"chord", *text}});

        if (auto chord = parseChord(bindings.summon))
            summonKey.emplace(getModifierKeysForChord(*chord),
                              *keyCodeFor(chord->key),
                              [this] { togglePanel(); });

        if (auto chord = parseChord(bindings.back))
            backKey.emplace(getModifierKeysForChord(*chord),
                            *keyCodeFor(chord->key),
                            [this] { goBack(); });

        if (auto chord = parseChord(bindings.cycle))
            cycleKey.emplace(getModifierKeysForChord(*chord),
                             *keyCodeFor(chord->key),
                             [this] { pressCycleHotKey(); });

        registerSlotHotKeys();
    }

    void registerSlotHotKeys()
    {
        for (auto& problem: slotHotKeys.registerChords(bindings))
            logEvent(problem.event, {{"chord", problem.chord}});
    }

    void setCapturing(bool shouldCapture)
    {
        if (capturing == shouldCapture)
            return;

        capturing = shouldCapture;
        registerHotKeys();

        if (capturingKeys)
            platform::setKeyCapturePassThrough(passThroughKeys());
    }

    // Each binding by the action name the settings page records it under.
    std::array<std::pair<std::string_view, std::string*>, 6> getNamedBindings()
    {
        return {{{"summon", &bindings.summon},
                 {"back", &bindings.back},
                 {"cycle", &bindings.cycle},
                 {"quit", &bindings.quit},
                 {"favourite", &bindings.favourite},
                 {"rename", &bindings.rename}}};
    }

    void assignBinding(const std::string& action, const std::string& canonical)
    {
        for (auto& [name, bound]: getNamedBindings())
            if (action == name)
                *bound = canonical;
    }

    void setBinding(const std::string& action, const std::string& text)
    {
        auto chord = parseChord(text);

        if (!chord)
        {
            settingsError = "Use a modifier with that key (or a function key).";
            return;
        }

        auto canonical = serialiseChord(*chord);

        if (auto owner = findChordOwner(action, *chord))
        {
            settingsError = "That chord is already bound to " + *owner + ".";
            return;
        }

        // Quit, favourite and rename only act inside the panel, where Rudder has the
        // keyboard; the three global hotkeys must not be ones the OS keeps.
        // Recording unregistered Rudder's own (setCapturing), so the chord
        // bound now reads as free and can be kept.
        if (action != "quit" && action != "favourite" && action != "rename"
            && !GlobalHotKey::isAvailable(getModifierKeysForChord(*chord),
                                          *keyCodeFor(chord->key)))
        {
            if constexpr (eacp::Platform::isWindows())
                settingsError = "Windows or another app already uses "
                                + displayChord(*chord) + ".";
            else
                settingsError = "macOS already uses " + displayChord(*chord)
                                + " (Keyboard Shortcuts in System Settings).";
            return;
        }

        assignBinding(action, canonical);
        settingsStore.doc(keybindingsDoc).set(bindings);

        if (capturingKeys)
            platform::setKeyCapturePassThrough(passThroughKeys());
    }

    // The binding other than `action` that `chord` already is, by name.
    std::optional<std::string> findChordOwner(const std::string& action,
                                              const Chord& chord)
    {
        auto canonical = serialiseChord(chord);

        for (auto& [name, bound]: getNamedBindings())
            if (action != name && *bound == canonical)
                return std::string {name};

        return describeSlotChordOwner(bindings, chord);
    }

    // --- Slots ----------------------------------------------------------------

    void pressSlotChord(const SlotPress& press)
    {
        if (press.action == SlotChordAction::jump)
            jumpToSlot(press.slot);
        else
            putInSlot(press.slot);
    }

    // A slot chord: straight to the slot's place, no panel. An open panel
    // closes first, as for the back hotkey.
    void jumpToSlot(std::size_t index)
    {
        if (panelVisible)
            cancel("slot-key");

        auto slotNumber = index + 1;

        if (index >= favourites.slots.size() || isSlotEmpty(favourites.slots[index]))
        {
            logEvent("slot.empty", {{"slot", slotNumber}});
            return;
        }

        auto& slot = favourites.slots[index];
        auto target =
            resolveSlotTarget(slot, collectRunningAppRows(), installedPaths);

        if (!target)
        {
            logEvent("slot.unavailable", {{"slot", slotNumber}, {"app", slot.app}});
            return;
        }

        logEvent("slot.open",
                 {{"slot", slotNumber},
                  {"kind", target->kind},
                  {"app", target->appId},
                  {"title", target->title},
                  {"running", target->running}});
        recordSlotUse(*target);
        openItem(*target);
    }

    // The slot chord with Shift: the selected row while the panel is up,
    // otherwise where the user is now. The open panel's badge is the
    // confirmation; with no panel, only the log says.
    void putInSlot(std::size_t index)
    {
        auto slotNumber = index + 1;
        auto slot =
            panelVisible ? makeSlotForSelectedRow() : makeSlotForCurrentPlace();

        if (!slot)
        {
            logEvent("slot.set-nothing",
                     {{"slot", slotNumber}, {"panel", panelVisible}});
            return;
        }

        // A bad hand edit in rudder.json would be overwritten with the last
        // good config.
        if (!favouritesError.empty())
        {
            logEvent("slot.set-fail",
                     {{"slot", slotNumber}, {"reason", "rudder.json has an error"}});
            return;
        }

        assignSlot(favourites.slots, index, *slot);
        favouritesDocument.set(favourites);
        logEvent("slot.set",
                 {{"slot", slotNumber},
                  {"title", slot->title},
                  {"app", slot->app},
                  {"branch", slot->branch},
                  {"directory", slot->directory},
                  {"url", slot->url},
                  {"path", slot->path}});

        if (panelVisible)
            publishResults();
    }

    std::optional<Slot> makeSlotForSelectedRow() const
    {
        if (filtered.empty())
            return std::nullopt;

        return makeSlotForRow(filtered[(std::size_t) selected]);
    }

    std::optional<Slot> makeSlotForCurrentPlace()
    {
        auto front = platform::frontmostApp();

        if (front.id.empty() || front.id.starts_with("pid:"))
            return std::nullopt;

        return makeSlotForFrontApp(front.id,
                                   front.name,
                                   providers.contextsFor(front.id),
                                   [this](const std::string& key)
                                   { return renames.nameFor(key); });
    }

    // Every running app as a row with its provider's contexts, read now:
    // allItems is the last summon's.
    std::vector<RudderItem> collectRunningAppRows()
    {
        auto rows = std::vector<RudderItem> {};

        for (auto& app: platform::runningApps())
        {
            auto row = RudderItem {};
            row.id = row.appId = app.id;
            row.title = app.name;
            row.contexts = providers.contextsFor(app.id);
            rows.push_back(std::move(row));
        }

        return rows;
    }

    // A slot counts like a pick from the panel, without a query to learn.
    void recordSlotUse(const RudderItem& item)
    {
        auto now = FrecencyStore::nowMs();
        auto front = platform::frontmostApp();

        if (pickMoves(item, front.id, providers.contextsFor(front.id)))
            frecency.touch(frecencyKey(item), now);

        recordPickedPlace(item, now);
    }

    // --- Back stack -----------------------------------------------------------

    // The "go back" hotkey: straight to the previous context, no panel. Each
    // press walks one further back; apps that quit meanwhile are skipped.
    void goBack()
    {
        if (panelVisible)
            cancel("back-key");

        logStack("back.press");

        while (auto target = backStack.back())
        {
            if (auto app = findRunning(*target))
            {
                logEvent("back.open", {{"app", app->name}});
                lateRaise.closedOnto(app->id, uptime());
                platform::activateApp(*app);
                return;
            }

            backStack.forget(*target);
        }
    }

    void observeWorkspace()
    {
        auto events = platform::WorkspaceEvents {};

        // Apps can activate while the panel is up (a provider raising itself);
        // only what the panel commits to counts (openItem records it).
        events.onActivated = [this](const platform::RunningApp& app)
        {
            if (panelVisible)
                return;

            askProviderThatLeftTheFront(app.id);

            if (auto target = lateRaise.activated(app.id, uptime()))
            {
                if (auto back = findRunningNow(*target))
                {
                    logEvent("late-raise.undo", {{"raised", app.name}, {"back-to", back->name}});
                    platform::activateApp(*back);
                    return;
                }
            }

            recordActivation(app.id);
            settleFocusLater();
        };

        // Rendering the icon now keeps the next summon free of it.
        events.onLaunched = [](const platform::RunningApp& app)
        {
            platform::forgetIcon(app.id);
            platform::appIcon(app);
        };

        events.onTerminated = [this](const platform::RunningApp& app)
        {
            if (panelVisible)
                markQuit(app.id);

            backStack.forget(app.id);
            platform::forgetIcon(app.id);
            forgetContexts(idOnlyContextKeys(app.id, providers.contextsFor(app.id)));
            providers.disconnect(app.id);
            focus.forget(app.id);
        };

        platform::observeWorkspace(std::move(events));
    }

    // Closed apps are searchable too. The list arrives from a background scan
    // and again whenever an app folder changes; an open panel picks it up at
    // its next summon.
    void watchInstalledApps()
    {
        platform::watchInstalledApps(
            [this](const std::vector<platform::InstalledApp>& apps)
            {
                installedItems.clear();
                installedPaths.clear();

                for (auto& app: apps)
                {
                    auto item = RudderItem {};
                    item.id = item.appId = app.id;
                    item.title = app.name;
                    item.subtitle = "Not running";
                    item.running = false;
                    item.path = app.path;
                    installedPaths[app.id] = app.path;
                    installedItems.push_back(std::move(item));
                }

                logEvent("apps.installed", {{"count", apps.size()}});
            });
    }

    // Every activation, through Rudder or not: the app and the context it
    // shows (a CowTerm pane) are stamped at the same moment, so the pane sits
    // just above its app in the empty query's list.
    void recordActivation(const std::string& appId)
    {
        auto now = MruStore::nowMs();
        mru.touch(appId, now);

        if (auto key = focus.activated(appId, now))
            mru.touch(*key, now);

        backStack.record(appId);
        logStack("app.activate", appId);
    }

    void logStack(std::string_view event, std::string_view appId = {}) const
    {
        auto stack = std::string {};

        for (auto& id: backStack.entries())
            stack += (stack.empty() ? "" : ",") + id;

        logEvent(event, {{"app", appId}, {"stack", stack}, {"walking", backStack.walking()}});
    }

    // An event about the highlighted row: what it is, then `fields`.
    void logSelectedRow(std::string_view event, std::initializer_list<sessionlog::Field> fields = {})
    {
        auto& item = filtered[(std::size_t) selected];
        auto line = sessionlog::formatEventLine(
            event,
            {{"row", selected}, {"kind", item.kind}, {"app", item.appId}, {"title", item.title}});
        auto extra = sessionlog::formatEventLine("", fields);
        writeLogLine(line + extra);
    }

    // --- Panel frame ------------------------------------------------------------

    // Where the user left the panel on the screen under the mouse, or centred.
    void placePanel()
    {
        auto area = platform::screenAreaUnderMouse();
        applyFrame(placedFrame(savedFrame(favourites.panel, area), area));
    }

    Frame currentFrame() const
    {
        auto position = window.getPosition();
        auto size = window.getSize();
        return {position.x, position.y, size.x, size.y};
    }

    void applyFrame(const Frame& frame)
    {
        quick_window::setPanelFrame(
            window, {frame.x, frame.y}, {frame.width, frame.height});
    }

    // The screen the panel's centre is on: where its frame is filed.
    Frame screenUnderPanel(const Frame& frame)
    {
        return platform::screenAreaAt(
            {frame.x + frame.width / 2.f, frame.y + frame.height / 2.f});
    }

    // A press on the panel's background or edge. Worked in screen points (the
    // window's position plus where the pointer is in it), so the window moving
    // under the pointer doesn't feed back into the drag. Clicks, focus and key
    // capture are untouched: the press never reaches a row or the query.
    void onFrameDrag(FrameDrag phase, std::uint8_t edges, Point at)
    {
        auto origin = window.getPosition();
        auto pointer = Point {origin.x + at.x, origin.y + at.y};

        if (phase == FrameDrag::reset)
        {
            frameDrag.reset();
            auto area = screenUnderPanel(currentFrame());
            applyFrame(placedFrame(std::nullopt, area));
            logEvent("panel-frame.reset");

            if (forgetFrame(favourites.panel, area))
                savePanelFrames();

            return;
        }

        if (phase == FrameDrag::begin)
        {
            logEvent("panel-frame.press", {{"edges", edges}});
            frameDrag = FrameDragState {currentFrame(), pointer, edges};
            return;
        }

        if (!frameDrag)
            return;

        auto frame = draggedFrame(frameDrag->start,
                                  frameDrag->edges,
                                  pointer.x - frameDrag->pointer.x,
                                  pointer.y - frameDrag->pointer.y);

        if (frame != currentFrame())
            applyFrame(frame);

        if (phase != FrameDrag::end)
            return;

        auto moved = frame != frameDrag->start;
        frameDrag.reset();
        logEvent("panel-frame.release", {{"moved", moved}});

        // A plain click is no move: nothing to remember.
        if (!moved)
            return;

        // Dropped part off the screen: back inside it, and remembered there.
        auto area = screenUnderPanel(frame);
        auto kept = clampedFrame(frame, area);

        if (kept != frame)
            applyFrame(kept);

        saveFrame(favourites.panel, area, kept);
        savePanelFrames();
    }

    // The frames go in rudder.json with the rest of the config, written the
    // way the favourite toggle writes it. Not while the file holds a bad hand
    // edit: that would overwrite the edit with the last good config.
    void savePanelFrames()
    {
        if (!favouritesError.empty())
        {
            logEvent("panel-frame.save-fail", {{"reason", "rudder.json has an error"}});
            return;
        }

        favouritesDocument.set(favourites);
    }

    struct FrameDragState
    {
        Frame start;
        Point pointer;
        std::uint8_t edges = 0;
    };

    std::optional<FrameDragState> frameDrag;

    // --- Key capture ------------------------------------------------------------

    // While the panel is up the keyboard is ours. The three hotkeys pass
    // through so they still toggle, go back and cycle -- except while a new
    // chord is being recorded.
    void startKeyCapture()
    {
        if (!permissions::isAccessibilityTrusted())
            return;

        auto capture = platform::KeyCapture {};
        capture.onKey = [this](const KeyEvent& event) { onCapturedKey(event); };
        capture.onModifiersChanged = [this](const ModifierKeys& modifiers)
        { changeCycleModifiers(modifiers, "cycle-release"); };
        capture.onMouseDownOutside = [this]
        { Threads::callAsync([this] { cancel("click-outside"); }); };

        // Capture has already switched itself off; the panel follows.
        capture.onAbort = [this](const std::string& reason)
        {
            logEvent("key-capture.abort", {{"reason", reason}});
            capturingKeys = false;
            cancel("key-capture-abort");
        };

        capturingKeys =
            platform::startKeyCapture(window, std::move(capture), passThroughKeys());
    }

    void stopKeyCapture()
    {
        if (!capturingKeys)
            return;

        capturingKeys = false;
        platform::stopKeyCapture();
    }

    // The keys the tap lets through to the global hotkeys: none while a new
    // chord is being recorded.
    std::vector<CaptureKey> passThroughKeys() const
    {
        auto keys = std::vector<CaptureKey> {};

        if (capturing)
            return keys;

        for (auto* text: {&bindings.summon, &bindings.back, &bindings.cycle})
            if (auto chord = parseChord(*text))
                if (auto key = captureKeyFor(*chord))
                    keys.push_back(*key);

        return keys;
    }

    void onCapturedKey(const KeyEvent& event)
    {
        // RUDDER_DEBUG_STALL_MS: hold the main thread on every key press, to
        // prove a stuck Rudder can't take the keyboard with it.
        static const auto stallMs =
            eacp::Strings::parseIntOr(eacp::getEnvValue("RUDDER_DEBUG_STALL_MS"));

        if (stallMs > 0 && event.type == KeyEventType::Down)
        {
            logEvent("debug.stall", {{"ms", stallMs}});
            std::this_thread::sleep_for(std::chrono::milliseconds {stallMs});
        }

        if (event.type != KeyEventType::Down)
            return;

        if (!capturing && isTakenAsHotKey(event))
            return;

        auto typed = event;

        if (isTypedBeforeSummonModifiersReleased(event))
        {
            typed.modifiers = {};
            typed.characters = event.charactersIgnoringModifiers;
            logCapturedKey(event, "delivered without the summon modifiers");
        }
        else
        {
            summonModifiersMayBeHeld = false;
            logCapturedKey(event, "delivered");
        }

        panel.keyDown(typed);
    }

    // The first letters after the summon often go down before the hotkey's
    // modifiers come up: Option+Space then "e" arrives as Option+E, which is
    // a dead key and types nothing.
    bool isTypedBeforeSummonModifiersReleased(const KeyEvent& event) const
    {
        if (capturing || !summonModifiersMayBeHeld
            || uptime() - summonUptime > summonModifiersReleaseSeconds)
            return false;

        auto chord = parseChord(bindings.summon);

        if (!chord || !(chord->control || chord->option || chord->command))
            return false;

        auto& mods = event.modifiers;
        return mods.control == chord->control && mods.alt == chord->option
               && mods.shift == chord->shift && mods.command == chord->command;
    }

    void logCapturedKey(const KeyEvent& event, const char* outcome) const
    {
        auto& mods = event.modifiers;
        logEvent("key-capture.key",
                 {{"code", event.keyCode},
                  {"cmd", mods.command},
                  {"ctrl", mods.control},
                  {"alt", mods.alt},
                  {"shift", mods.shift},
                  {"outcome", outcome},
                  {"ms-after-summon", millis(uptime() - summonUptime)}});
    }

    // The global hotkeys reach Rudder as hotkeys. The slot chords aren't let
    // through the tap (it takes four at most), so they are handled here.
    bool isTakenAsHotKey(const KeyEvent& event)
    {
        if (isGlobalHotKey(event))
        {
            logCapturedKey(event, "ignored as hotkey");
            return true;
        }

        auto press =
            findSlotPress(bindings, event.keyCode, heldModifiersOf(event.modifiers));

        if (!press)
            return false;

        logCapturedKey(event, "slot");
        pressSlotChord(*press);
        return true;
    }

    bool isGlobalHotKey(const KeyEvent& event) const
    {
        return isChord(event, bindings.summon) || isChord(event, bindings.back)
               || isChord(event, bindings.cycle);
    }

    static bool isChord(const KeyEvent& event, const std::string& text)
    {
        auto chord = parseChord(text);

        auto& mods = event.modifiers;
        return chord
               && matchesChord(
                   *chord, event.keyCode, mods.control, mods.alt, mods.shift, mods.command);
    }

    // From the OS at the moment of the call, never the summon's snapshot.
    std::optional<platform::RunningApp> findRunningNow(const std::string& id)
    {
        return platform::findRunningApp(id);
    }

    std::optional<platform::RunningApp> findRunning(const std::string& id)
    {
        for (auto& app: running)
            if (app.id == id)
                return app;

        for (auto& app: platform::runningApps())
            if (app.id == id)
                return app;

        return std::nullopt;
    }

    // --- Panel ----------------------------------------------------------------

    void togglePanel()
    {
        logEvent("switcher.hotkey", {{"visible", panelVisible}});
        hotkeyTime = uptime();

        if (panelVisible)
            cancel("hotkey");
        else
            reveal(false, "hotkey");
    }

    // The cycle hotkey, cmd-tab style: opens the panel with the selection on
    // the previous row, or moves the selection down in an open panel.
    void pressCycleHotKey()
    {
        auto chord = parseChord(bindings.cycle);

        if (!chord)
            return;

        logEvent("cycle.hotkey",
                 {{"visible", panelVisible}, {"cycling", cycleGesture.isCycling()}});
        performCycleStep(cycleGesture.pressCycleChord(
                             panelVisible, doesChordHaveModifiers(*chord)),
                         "cycle-hotkey");
    }

    void changeCycleModifiers(const ModifierKeys& modifiers, std::string_view via)
    {
        auto chord = parseChord(bindings.cycle);

        if (!chord)
            return;

        auto isHeld = isAnyChordModifierHeld(*chord, heldModifiersOf(modifiers));
        performCycleStep(cycleGesture.changeHeldModifiers(isHeld), via);
    }

    void performCycleStep(CycleStep step, std::string_view via)
    {
        switch (step)
        {
            case CycleStep::nothing:
                return;

            case CycleStep::openPanel:
                hotkeyTime = uptime();
                reveal(false, via);
                return;

            case CycleStep::openPanelCycling:
                revealCycling(via);
                return;

            case CycleStep::moveSelectionDown:
                cycleSelection(1);
                return;

            case CycleStep::moveSelectionUp:
                cycleSelection(-1);
                return;

            case CycleStep::pickSelection:
                activateSelection(via);
                return;
        }
    }

    void revealCycling(std::string_view via)
    {
        hotkeyTime = uptime();
        reveal(false, via);
        // Keys typed now carry the cycle chord's modifiers, not the summon's.
        summonModifiersMayBeHeld = false;
        // A quick tap can let go of the modifiers before capture was on to see it.
        changeCycleModifiers(Keyboard::getModifiers(), "cycle-tap");
    }

    void reveal(bool showSettings, std::string_view via)
    {
        logEvent("switcher.open", {{"via", via}, {"settings", showSettings}});
        visit = SwitcherVisit {FrecencyStore::nowMs()};
        summonUptime = uptime();
        summonModifiersMayBeHeld = true;
        // First, so keys typed while the panel is being built are swallowed;
        // they run on the main thread after this reveal returns.
        startKeyCapture();
        logEvent("switcher.key-capture-on");

        // BEFORE the panel takes key: that app gets focus back on the way out.
        quick_window::rememberFrontmostApp();
        origin = platform::frontmostApp();
        screenRecordingCheckedThisSummon = false;
        panel.setFooterHint({});
        panel.setScreenRecordingButtonShown(false);
        lateRaise.reset();
        focusedAtSummon = providers.focusedContexts();
        previewUndo.reset(focusedAtSummon);

        panel.reset(showSettings);
        // A failed open's message lasts one summon; a bad favourites file's
        // until it's fixed.
        panel.setFooterError(favouritesError);
        resetPanel();
        settingsError.clear();
        publishSettings();

        if (!window.isVisible())
            placePanel();

        window.setVisible(true);
        panelVisible = true;

        quick_window::raiseAboveFullScreen(window);
        quick_window::takeKeyForTyping(window);
        // Without this, macOS routes every keystroke to the app underneath.
        quick_window::activateForPanel(summonUptime);

        panel.focus();
        askForRankingMaterials();
        syncAccessibilityGate(true);
        platform::watchWindows(running,
                               [this](const std::string& appId) { onWindowsChanged(appId); });
        logEvent("switcher.shown", {{"rows", filtered.size()}, {"ms", millis(uptime() - summonUptime)}});
    }

    void hidePanel()
    {
        if (!panelVisible)
            return;

        logEvent("switcher.hide");
        panelVisible = false;
        cycleGesture.endCycling();
        setCapturing(false);
        panel.closePermissions();
        syncAccessibilityGate(false);
        stopKeyCapture();
        platform::stopWatchingWindows();
        platform::removePreviewSnapshot();
        previewedId.clear();
        putPreviewedAppsBack(previewUndo.takeUndo());

        // Deferred on macOS: hiding a key panel while the app is active
        // promotes another window; deactivation must land first.
        quick_window::hideYieldingActivation(window,
                                             [this]
                                             {
                                                 // A summon landing inside
                                                 // that deferral makes this
                                                 // hide stale.
                                                 if (panelVisible)
                                                     return;

                                                 // Never a tap without a
                                                 // panel.
                                                 stopKeyCapture();
                                                 window.setVisible(false);
                                                 logEvent("switcher.ordered-out");
                                             });
    }

    // The unlock overlay shows while the panel is up without the grant. macOS
    // has no notification for a TCC change, so the grant is checked once a
    // second -- but only while the overlay is on screen, so an idle Rudder
    // never wakes for it. `opening` is a fresh summon: like Tamby's gate, it
    // opens the pane right away.
    void syncAccessibilityGate(bool opening)
    {
        auto trusted = permissions::isAccessibilityTrusted();
        auto gate = panelVisible && !trusted;

        panel.setAccessibilityGate(gate);

        if (!gate)
        {
            accessibilityPoll.reset();
            return;
        }

        if (opening)
            permissions::openAccessibilitySettings();

        if (!accessibilityPoll)
            accessibilityPoll.emplace([this] { checkAccessibility(); }, 1);
    }

    void checkAccessibility()
    {
        if (!permissions::isAccessibilityTrusted())
            return;

        logEvent("permissions.accessibility-granted");

        // Live preview works from here on: lift the overlay.
        syncAccessibilityGate(false);
        publishSettings();
        panel.focus();
    }

    void onPanelActivationChanged(bool isKey)
    {
        logEvent("switcher.key-window", {{"is-key", isKey}});

        // The unlock flow and the Permissions… panel send the user to System
        // Settings and back; the panel waits for them instead of hiding.
        if (isKey || !window.isVisible() || panel.accessibilityGateShown()
            || panel.permissionsShown() || capturingKeys)
            return;

        Threads::callAsync(
            [this]
            {
                if (window.isVisible() && panelVisible)
                    cancel("focus-lost");
            });
    }

    // A fresh list for this summon: every running app, most recent first,
    // with its contexts attached, selection on the previous app.
    void resetPanel()
    {
        frontAppId = origin.id;
        running = platform::runningApps();
        query.clear();
        allItems.clear();

        for (auto& app: running)
        {
            auto item = RudderItem {};
            item.id = app.id;
            item.title = app.name;
            item.appId = app.id;
            item.contexts = contextsFor(app);
            item.subtitle = app.id == frontAppId ? "Current" : "";
            allItems.push_back(std::move(item));
        }

        orderBaseList();

        filtered = rankVisibleRows();
        selected = initialSelection(filtered, query, frontAppId);
        pendingPreview.reset();
        previewedId.clear();
        previewedAppId.clear();
        previewWindows.clear();
        previewShown = false;
        dumpReason = PanelDumpReason::summon;
        publishResults();
    }

    // The base list: the running apps and the favourites together, most
    // recently used first (favourites never used below running apps never
    // used), then the installed apps that aren't running. Rebuilds the
    // favourite rows from `favourites` and the closed ones from
    // installedItems; keeps the running app rows as they are.
    void orderBaseList()
    {
        std::erase_if(allItems,
                      [](const RudderItem& item)
                      { return item.kind == "favourite" || !item.running; });

        auto starred = favouriteItems(favourites);
        allItems.insert(allItems.end(), starred.begin(), starred.end());

        // The app the panel was summoned over is on top whatever its stamp
        // says, so the previous app is always the second row.
        allItems = orderByRecency(std::move(allItems),
                                  [this](const std::string& key)
                                  {
                                      return key == frontAppId ? INT64_MAX
                                                               : mru.lastUsed(key);
                                  });

        auto closed = orderByRecency(installedItems,
                                     [this](const std::string& key)
                                     { return mru.lastUsed(key); });
        allItems = mergeInstalled(std::move(allItems), closed);
    }

    void setQuery(const std::string& text)
    {
        if (!panelVisible)
            return;

        query = text;
        visit.queryEdits++;
        filtered = rankVisibleRows();
        selected = initialSelection(filtered, query, frontAppId);
        logEvent("switcher.query", {{"text", query}, {"rows", filtered.size()}});
        previewSelection();
        dumpReason = PanelDumpReason::query;
        publishResults();
    }

    void moveSelection(int delta)
    {
        if (!panelVisible || filtered.empty())
            return;

        selectRow(std::clamp(selected + delta, 0, (int) filtered.size() - 1), delta);
    }

    // The cycle chord walks round the list instead of stopping at its ends.
    void cycleSelection(int delta)
    {
        if (!panelVisible || filtered.empty())
            return;

        selectRow(calculateWrappedRow(selected, delta, (int) filtered.size()),
                  delta);
    }

    void selectRow(int row, int delta)
    {
        auto start = uptime();
        selected = row;
        visit.highlightMoves++;
        previewSelection();
        publishResults();
        logSelectedRow("switcher.highlight", {{"delta", delta}});
        logEvent("switcher.move", {{"ms", millis(uptime() - start)}});
    }

    // Grazer's palette preview, for windows: whenever the results change -- a
    // keystroke or an arrow -- a snapshot of the selection's window shows
    // behind the panel at once. Skipped when the selection didn't change.
    void previewSelection()
    {
        if (filtered.empty())
            return;

        auto& item = filtered[(std::size_t) selected];

        if (item.id == previewedId)
            return;

        previewedId = item.id;
        previewedAppId = item.appId;
        previewWindows.clear();
        previewShown = false;

        // A closed app has no window to show. Nothing is ever launched for a
        // preview, and no page opened: a web row waits for Enter.
        if (!item.running || item.kind == "web")
        {
            platform::hidePreviewSnapshot();
            return;
        }

        // A favourite previews only what is already open: the tab showing its
        // url, or its app if running. Anything else stays unopened.
        auto target = item.kind == "favourite" ? openTargetFor(item)
                                               : std::optional<RudderItem> {item};

        if (!target)
        {
            platform::hidePreviewSnapshot();
            return;
        }

        target->id = item.id;
        previewedAppId = target->appId;

        // After the next frame: the list shows the keystroke first, and the
        // capture follows at once.
        pendingPreview = *target;
        panel.repaint();
    }

    // A preview never activates, raises or focuses another app's window; it
    // shows a snapshot of it. Only a provider's context switch (CowTerm's pane)
    // reaches into another app.
    void previewNow(const RudderItem& item)
    {
        if (!panelVisible || previewedId != item.id)
            return;

        auto app = findRunningNow(item.appId);

        if (!isPreviewable(item, app.has_value()))
        {
            platform::hidePreviewSnapshot();
            return;
        }

        // Without key capture (no grant), a provider focusing its pane
        // (CowTerm) would take key and close us.
        if (!capturingKeys)
            return;

        // The app only switches to the context, never raising itself: that
        // would land late, over wherever the user went next.
        auto switchedContext = false;

        if (auto request = contextRequestFor(item, ContextPhase::preview))
            if (activateContext(item.appId, request->contextId, request->raise))
            {
                previewUndo.previewed(item.appId);
                switchedContext = true;
            }

        // A provider's switch must not land after the panel has closed onto
        // something else.
        lateRaise.previewed(item.appId);

        capturePreview(item, *app);

        // The provider redraws its window after switching; capture it again
        // once that has landed.
        if (switchedContext)
            Threads::callAfter(Time::MS {contextSwitchRedrawMs},
                               [this, item]
                               {
                                   if (!panelVisible || previewedId != item.id)
                                       return;

                                   if (auto appNow = findRunningNow(item.appId))
                                       capturePreview(item, *appNow);
                               });
    }

    // Off the main thread: a hung app answers late, and only its own preview
    // waits.
    void capturePreview(const RudderItem& item, const platform::RunningApp& app)
    {
        auto start = uptime();
        auto id = item.id;
        auto label = app.name + (item.kind == "window" ? " / " + item.title : std::string {});
        auto windowId = item.kind == "window" ? item.contextId : std::string {};

        platform::previewApp(
            app,
            windowId,
            isScreenRecordingAllowedThisSummon(),
            [this, id, label, start](platform::PreviewResult result)
            {
                if (!panelVisible || previewedId != id)
                    return;

                previewShown = result.snapshotShown;
                previewWindows = std::move(result.windowTitles);

                if (previewShown)
                    logEvent("preview.snapshot",
                             {{"target", label},
                              {"width", result.snapshotWidth},
                              {"height", result.snapshotHeight},
                              {"ms", millis(uptime() - start)},
                              {"path", result.snapshotPath}});
                else
                    logEvent("preview.no-snapshot",
                             {{"target", label},
                              {"ms", millis(uptime() - start)},
                              {"reason", result.snapshotPath}});

                publishResults();
            });
    }

    // Checked at the first preview of each summon. macOS gives a running
    // Rudder a new Screen Recording grant only once it relaunches, so the
    // footer and the preview pane's button lead to the Permissions… panel,
    // which opens the Settings pane and then offers the relaunch.
    bool isScreenRecordingAllowedThisSummon()
    {
        if (screenRecordingCheckedThisSummon)
            return screenRecordingAllowed;

        screenRecordingCheckedThisSummon = true;
        screenRecordingAllowed = platform::screenRecordingAllowedRequestingOnce();

        if (!screenRecordingAllowed)
            explainMissingScreenRecording();

        return screenRecordingAllowed;
    }

    void explainMissingScreenRecording()
    {
        logEvent("preview.no-screen-recording");
        panel.setScreenRecordingButtonShown(true);
        panel.setFooterHint("Window previews need Screen Recording: press Allow Screen "
                            "Recording on the right.");
    }

    // --- Favourites ---------------------------------------------------------------

    // ~/.config/rudder.json: one pretty-printed document, read and written
    // through emberstore (a Document at that exact path), Rudder's own writes
    // in a stable (sorted-key) order, and meant to be edited by hand or by an
    // agent. Edits from outside are picked up as they land; a bad one is
    // reported in the footer and the last good list stays.
    static eacp::FilePath favouritesPath()
    {
        return eacp::FilePath {getFavouritesFilePath().string()};
    }

    void loadFavourites()
    {
        auto path = favouritesPath();
        std::fprintf(stderr, "Rudder favourites: %s\n", path.str().c_str());

        auto folder = std::filesystem::path {path.str()}.parent_path();
        auto error = std::error_code {};
        std::filesystem::create_directories(folder, error);

        migrateFavourites();

        if (!std::filesystem::exists(path.str()))
            favouritesDocument.set(favourites);

        reloadFavourites();
        migratePanelFrames();

        // The watcher sits on ~/.config and reacts to rudder.json alone, so an
        // editor's save-by-rename is seen and other files' churn isn't.
        favouritesWatcher.emplace(path, [this] { reloadFavourites(); });
    }

    // Favourites used to live in Rudder's emberstore folder. Moved over once,
    // only when the new file isn't there yet, then the old one goes.
    void migrateFavourites() const
    {
        auto old = (durable.directory() / "favourites.json").str();
        auto now = favouritesPath().str();

        if (!std::filesystem::exists(old) || std::filesystem::exists(now))
            return;

        auto error = std::error_code {};
        std::filesystem::copy_file(old, now, error);

        if (error)
        {
            logEvent("favourites.migrate-fail", {{"from", old}, {"error", error.message()}});
            return;
        }

        std::filesystem::remove(old, error);
        logEvent("favourites.migrate", {{"from", old}, {"to", now}});
    }

    // The panel's frames used to live in Rudder's emberstore folder. Taken into
    // rudder.json once, only when it has no "panel" yet, then the old file goes.
    void migratePanelFrames()
    {
        auto old = (durable.directory() / "panel-frames.json").str();

        if (!std::filesystem::exists(old) || !favouritesError.empty())
            return;

        auto file = std::ifstream {old};
        auto text = std::string {std::istreambuf_iterator<char> {file}, {}};
        file.close();

        auto error = std::string {};
        auto adopted = adoptPanelFrames(favourites, text, error);

        if (adopted && !favouritesDocument.set(favourites))
        {
            logEvent("panel-frame.migrate-fail", {{"path", favouritesPath().str()}});
            return;
        }

        if (!error.empty())
            logEvent("panel-frame.migrate-drop", {{"from", old}, {"error", error}});
        else if (adopted)
            logEvent("panel-frame.migrate", {{"from", old}, {"to", favouritesPath().str()}});

        auto removed = std::error_code {};
        std::filesystem::remove(old, removed);
    }

    void reloadFavourites()
    {
        auto file = std::ifstream {favouritesPath().str()};

        if (!file)
            return;

        auto text = std::string {std::istreambuf_iterator<char> {file}, {}};
        auto result = parseFavourites(text);

        if (!result.list)
        {
            logEvent("favourites.load-fail", {{"error", result.error}});
            favouritesError = result.error;
            panel.setFooterError(favouritesError);
            return;
        }

        // A panel frame alone (our own drag's write, say) leaves the rows be.
        auto rowsChanged = result.list->favourites != favourites.favourites
                           || result.list->browser != favourites.browser
                           || result.list->searchUrl != favourites.searchUrl
                           || result.list->slots != favourites.slots;

        favourites = std::move(*result.list);
        favouritesError.clear();
        panel.setFooterError({});
        logEvent("favourites.load", {{"count", favourites.favourites.size()}});

        if (panelVisible && rowsChanged)
            rebuildFavouriteRows();
    }

    // The favourite rows changed under an open panel: swap them in, keep the
    // query.
    void rebuildFavouriteRows()
    {
        orderBaseList();
        filtered = rankVisibleRows();
        selected = std::clamp(selected, 0, std::max((int) filtered.size() - 1, 0));
        publishResults();
    }

    // The rename binding: only a provider's context can be renamed. The
    // selected row's title to start the editor from, or nothing.
    std::optional<std::string> renamableSelection()
    {
        if (!panelVisible || filtered.empty())
            return std::nullopt;

        auto& item = filtered[(std::size_t) selected];

        if (item.kind != "context")
            return std::nullopt;

        return item.title;
    }

    // The editor's Enter: name the selection (empty clears the name), keyed
    // so it sticks to the branch or directory, not this one pane.
    void renameSelected(const std::string& name)
    {
        if (!panelVisible || filtered.empty())
            return;

        auto& item = filtered[(std::size_t) selected];

        if (item.kind != "context")
            return;

        auto key = frecencyKey(item);
        renames.set(key, name);
        logSelectedRow("switcher.rename", {{"key", key}, {"name", renames.nameFor(key)}});

        for (auto& app: running)
            for (auto& row: allItems)
                if (row.kind == "app" && row.running && row.appId == app.id)
                    row.contexts = contextsFor(app);

        refreshListedRows();
    }

    // The favourite binding: star the selection, or unstar a favourite.
    void toggleFavouriteSelected()
    {
        if (!panelVisible || filtered.empty())
            return;

        auto favourite = favouriteFor(filtered[(std::size_t) selected]);

        if (!favourite)
            return;

        auto added = toggleFavourite(favourites, *favourite);
        logSelectedRow("switcher.favourite", {{"added", added}});
        favouritesDocument.set(favourites);
        rebuildFavouriteRows();
    }

    // What a favourite stands for among things already open: the tab showing
    // its url, or its app's row if the app is running.
    std::optional<RudderItem> openTargetFor(const RudderItem& favourite)
    {
        if (!favourite.url.empty())
            return contextForUrl(allItems, favourite.url);

        if (!favourite.appId.empty())
            if (auto app = findRunningNow(favourite.appId))
            {
                auto row = RudderItem {};
                row.id = row.appId = app->id;
                row.title = app->name;
                return row;
            }

        return std::nullopt;
    }

    void openFavourite(const RudderItem& favourite)
    {
        if (!favourite.url.empty())
        {
            openLink(favourite.url, favourite.openWith, favourite.title);
            return;
        }

        // The running app is reused, not launched again.
        if (auto open = openTargetFor(favourite))
        {
            openItem(*open);
            return;
        }

        if (!favourite.appId.empty())
        {
            if (auto path = installedPaths.find(favourite.appId); path != installedPaths.end())
            {
                auto closed = RudderItem {};
                closed.id = closed.appId = favourite.appId;
                closed.title = favourite.title;
                closed.running = false;
                closed.path = path->second;
                openItem(closed);
            }

            return;
        }

        if (favourite.path.empty())
            return;

        logEvent("open.favourite", {{"title", favourite.title}});
        quick_window::rememberAppForHandoff(0);
        hidePanel();

        // Whichever app opens it is meant to come forward, a previewed one
        // included.
        lateRaise.reset();
        platform::openPath(favourite.path);
    }

    WebSettings webSettings() const { return {favourites.browser, favourites.searchUrl}; }

    // Every link Rudder opens goes through here: a url favourite, the web
    // row. A provider tab already showing the url is reused; otherwise it
    // opens in `openWith`, else the configured browser, else the default.
    void openLink(const std::string& url, const std::string& openWith, const std::string& label)
    {
        if (auto open = contextForUrl(collectRunningAppRows(), url))
        {
            openItem(*open);
            return;
        }

        auto app = browserFor(openWith, favourites.browser);

        // Checked before the panel goes, so the footer can say why nothing
        // opened -- never quietly the default browser instead.
        if (!app.empty() && !platform::hasApp(app))
        {
            logEvent("open.link-fail", {{"app", app}});
            panel.setFooterError("No app with bundle id " + app);
            return;
        }

        logEvent("open.link", {{"title", label}});
        quick_window::rememberAppForHandoff(0);
        hidePanel();

        // Whichever app opens it is meant to come forward, a previewed one
        // included.
        lateRaise.reset();
        platform::openUrl(url, app);
    }

    // --- Contexts ---------------------------------------------------------------

    // Provider apps (Grazer's tabs, ...) connect over the contexts socket. The
    // server is up before rudder.started goes out, so the apps that hear it
    // can connect straight away.
    void serveContexts()
    {
        contextServer.onHello = [this](int connection, const protocol::Hello& hello)
        {
            connectionHellos[connection] = hello;
            connectProvider(connection, hello);
        };

        contextServer.onContexts =
            [this](int connection, const std::vector<protocol::Context>& pushed)
        {
            // An app that said hello before its first window showed is filed
            // under its bundle id until a push finds its row.
            if (auto hello = connectionHellos.find(connection);
                hello != connectionHellos.end()
                && providerAppId(hello->second) != connectionApps[connection])
                connectProvider(connection, hello->second);

            auto app = connectionApps.find(connection);

            if (app == connectionApps.end() || providerConnection[app->second] != connection)
                return;

            auto contexts = std::vector<RudderContext> {};

            for (auto& context: pushed)
            {
                auto converted =
                    RudderContext {context.id, context.title, context.subtitle, context.url};
                converted.open = context.open;
                converted.path = context.path;
                converted.branch = context.branch;
                converted.repo = context.repo;
                converted.focused = context.focused;
                contexts.push_back(std::move(converted));
            }

            contexts = closingContexts.removeClosingContexts(
                app->second, std::move(contexts), FrecencyStore::nowMs());

            logEvent("provider.contexts", {{"app", app->second}, {"count", contexts.size()}});
            trackFocus(app->second, contexts);
            forgetContexts(
                goneContextKeys(app->second, providers.contextsFor(app->second), contexts));
            panelDump.writePush(FrecencyStore::nowMs(), app->second, contexts);
            providers.setContexts(app->second, std::move(contexts));
        };

        contextServer.onClosed = [this](int connection)
        {
            auto app = connectionApps.find(connection);

            if (app == connectionApps.end())
                return;

            auto bundleId = app->second;
            connectionApps.erase(app);
            connectionHellos.erase(connection);

            if (providerConnection[bundleId] != connection)
                return;

            logEvent("provider.gone", {{"app", bundleId}});
            providerConnection.erase(bundleId);
            forgetContexts(idOnlyContextKeys(bundleId, providers.contextsFor(bundleId)));
            providers.disconnect(bundleId);
            focus.forget(bundleId);
        };

        contextServer.onRankingMaterials = std::bind_front(&RudderApp::takeRankingMaterials, this);

        providers.onChanged = [this] { refreshContexts(); };

        if (!contextServer.start())
            logEvent("provider.socket-unavailable");
    }

    void connectProvider(int connection, const protocol::Hello& hello)
    {
        auto appId = providerAppId(hello);
        logEvent("provider.hello", {{"name", hello.app}, {"app", appId}});

        if (auto previous = connectionApps.find(connection);
            previous != connectionApps.end() && previous->second != appId
            && providerConnection[previous->second] == connection)
        {
            providerConnection.erase(previous->second);
            providers.disconnect(previous->second);
        }

        connectionApps[connection] = appId;

        // A newer connection from the same app takes over its contexts; the
        // older one closing later mustn't drop them.
        providerConnection[appId] = connection;
        auto sendClose = ContextProviders::SendClose {};

        if (hello.canClose)
            sendClose = [this, connection](const std::string& contextId)
            { contextServer.send(connection, protocol::Close {contextId}); };

        providers.connect(
            {hello.app, appId, hello.pid},
            [this, connection](const std::string& contextId, bool raise)
            { contextServer.send(connection, protocol::Activate {contextId, raise}); },
            std::move(sendClose));
        contextServer.send(connection, protocol::RankingMaterialsRequest {});
    }

    // Each summon asks every provider for the inputs of its own ordering; an app
    // built before the request never answers, and its rows keep Rudder's order.
    void askForRankingMaterials()
    {
        for (auto& [appId, connection]: providerConnection)
            contextServer.send(connection, protocol::RankingMaterialsRequest {});

        logEvent("provider.materials-asked", {{"apps", providerConnection.size()}, {"why", "summon"}});
    }

    // Grazer and CowTerm change what they show while Rudder is hidden; asking
    // as one leaves the front means a summon then Enter already has its rows
    // as they were when Jamie left it.
    void askProviderThatLeftTheFront(const std::string& activatedAppId)
    {
        auto providerAppIds = std::set<std::string> {};

        for (auto& [appId, connection]: providerConnection)
            providerAppIds.insert(appId);

        auto leaving = findProviderThatLeftTheFront(frontAppIdWhileHidden, activatedAppId, providerAppIds);
        frontAppIdWhileHidden = activatedAppId;

        if (!leaving)
            return;

        contextServer.send(providerConnection[*leaving], protocol::RankingMaterialsRequest {});
        logEvent("provider.materials-asked", {{"apps", 1}, {"app", *leaving}, {"why", "left-front"}});
    }

    void takeRankingMaterials(int connection, protocol::RankingMaterials reply)
    {
        auto app = connectionApps.find(connection);

        if (app == connectionApps.end() || providerConnection[app->second] != connection)
            return;

        auto parseStart = uptime();
        auto ordering = readAppOrdering(app->second, reply);
        logEvent("provider.materials",
                 {{"app", app->second},
                  {"ordering", reply.ordering},
                  {"parse-ms", millis(uptime() - parseStart)}});

        if (ordering)
            providers.setAppOrdering({app->second, std::move(*ordering)});
    }

    // The id of the app row a provider's contexts belong under: the running
    // app with the provider's pid. On macOS that is its bundle id anyway;
    // Windows has no bundle ids, and names apps by executable.
    std::string providerAppId(const protocol::Hello& hello)
    {
        for (auto& app: platform::runningApps())
            if (app.pid == hello.pid)
                return app.id;

        return hello.bundleId;
    }

    // Every activate Rudder sends a provider, logged with the exact id, so a
    // pick can be matched to what the app did with it.
    bool activateContext(const std::string& appId, const std::string& contextId, bool raise)
    {
        auto sent = providers.activate(appId, contextId, raise);
        logEvent("provider.activate",
                 {{"app", appId},
                  {"context", contextId},
                  {"raise", raise ? "yes" : "no"},
                  {"sent", sent ? "yes" : "no-provider"}});
        return sent;
    }

    // Contexts that are gone -- closed from Rudder or in their app, expired,
    // or only ever named by an id their app won't keep -- lose their
    // frecency, their recency and their rename. Otherwise a context that
    // turns up on the same key later (Grazer reuses tab ids after a restart)
    // would inherit them.
    void forgetContexts(const std::vector<std::string>& keys)
    {
        for (auto& key: keys)
        {
            logEvent("frecency.forget", {{"key", key}});
            frecency.forget(key);
            learnedPicks.forgetDestination(key);
            mru.forget(key);
            renames.forget(key);
            focus.forgetKey(key);
        }
    }

    // A push may move the provider's focus: that's the user working there.
    // Never while the panel is up -- previews move it, and only a pick counts
    // then; Esc's undo puts it back to what the tracker last saw.
    void trackFocus(const std::string& appId, const std::vector<RudderContext>& contexts)
    {
        if (panelVisible)
            return;

        auto now = FrecencyStore::nowMs();
        auto frontmost = platform::frontmostApp().id == appId;

        if (auto key = focus.pushed(appId, contexts, frontmost, now))
        {
            logEvent("focus.record", {{"app", appId}, {"key", *key}});
            mru.touch(*key, now);
            settleFocusLater();
        }
    }

    // A dwell later: the front app's focused context, if it held, earns its
    // fraction of a pick.
    void settleFocusLater()
    {
        Threads::callAfter(Time::MS {FocusTracker::dwellMs + 250},
                           [this]
                           {
                               if (panelVisible)
                                   return;

                               auto now = FrecencyStore::nowMs();

                               if (auto key = focus.settle(platform::frontmostApp().id, now))
                               {
                                   logEvent("focus.held", {{"key", *key}});
                                   frecency.touch(*key, now, FocusTracker::focusWeight);
                               }
                           });
    }

    // A provider pushed or went away while the panel is up: every running
    // app's rows pick up their current contexts and windows.
    void refreshContexts()
    {
        if (!panelVisible)
            return;

        for (auto& app: running)
            refreshAppRows(app.id);
    }

    // What an app row carries as children: a provider's contexts, then the
    // app's own windows as Rudder last saw them.
    std::vector<RudderContext> contextsFor(const platform::RunningApp& app)
    {
        auto contexts = contextsFocusedAtSummon(app.id);

        for (auto& context: contexts)
            context.name = renames.nameFor(contextKey(app.id, context));

        for (auto& window: platform::cachedWindows(app))
        {
            auto context = RudderContext {};
            context.id = window.id;
            context.title = window.title;
            context.subtitle = window.minimized ? "Minimised" : "";
            context.kind = "window";
            contexts.push_back(std::move(context));
        }

        return contexts;
    }

    // A provider's contexts as it pushed them last, but focused where it was
    // at summon: previews move the focus, and the list mustn't move with it.
    std::vector<RudderContext> contextsFocusedAtSummon(const std::string& appId)
    {
        auto focused = focusedAtSummon.find(appId);
        auto focusedContextId =
            focused != focusedAtSummon.end() ? focused->second : std::string {};
        return withFocusAt(providers.contextsFor(appId), focusedContextId);
    }

    // An app's windows changed while the panel is up (the first enumeration
    // landing, or an AX observer): refresh its rows, keeping the selection on
    // the same row where it still exists.
    void onWindowsChanged(const std::string& appId)
    {
        if (panelVisible)
            refreshAppRows(appId);
    }

    void refreshAppRows(const std::string& appId)
    {
        auto app = findRunning(appId);

        if (!app)
            return;

        for (auto& item: allItems)
            if (item.appId == appId && item.kind == "app" && item.running)
                item.contexts = contextsFor(*app);

        refreshListedRows();
    }

    // A push, a window change or a rename while the panel is up: the listed
    // rows take their live data in place. Which rows, their order and the
    // selection change only on a keystroke or a summon; a row whose context
    // closed in its app stays listed until then.
    void refreshListedRows()
    {
        auto fresh = rankVisibleRows();
        filtered = refreshListedRowsInPlace(std::move(filtered), fresh);
        publishResults();
    }

    // The quit binding (⌃Q by default): quit the selection, cmd-tab style. The panel stays up; the row
    // turns "not running" when the app is actually gone (markQuit), so an app
    // that refuses -- an unsaved-changes dialog -- simply stays running.
    // On an open context of an app that closes contexts (canClose), it
    // closes just that tab or pane instead, and its row leaves the list at
    // once (ClosingContexts).
    void quitSelected()
    {
        if (!panelVisible || filtered.empty())
            return;

        auto& item = filtered[(std::size_t) selected];

        if (item.kind == "context" && providers.close(item.appId, item.contextId))
        {
            logSelectedRow("switcher.close-context");
            removeClosedRow(item);
            return;
        }

        if (auto app = findRunningNow(item.appId))
        {
            logSelectedRow("switcher.quit-app");
            platform::quitApp(*app);
        }
    }

    // The row goes at once and the selection stays at its index, so the next
    // row is highlighted.
    void removeClosedRow(const RudderItem& item)
    {
        closingContexts.markClosing(item.appId, item.contextId, FrecencyStore::nowMs());
        closingContexts.removeClosingRows(filtered, FrecencyStore::nowMs());
        selected = std::clamp(selected, 0, std::max((int) filtered.size() - 1, 0));
        previewSelection();
        publishResults();
    }

    // An app quit while the panel is up: its rows become closed apps in place
    // (or go, if it isn't installed anywhere Rudder lists), keeping the query
    // and the selection.
    void markQuit(const std::string& appId)
    {
        auto path = installedPaths.find(appId);

        auto update = [&](std::vector<RudderItem>& items)
        {
            if (path == installedPaths.end())
            {
                std::erase_if(items,
                              [&](const RudderItem& item) { return item.appId == appId; });
                return;
            }

            for (auto& item: items)
            {
                if (item.appId != appId)
                    continue;

                item.running = false;
                item.subtitle = "Not running";
                item.path = path->second;
            }
        };

        update(allItems);
        update(filtered);
        selected = std::clamp(selected, 0, std::max((int) filtered.size() - 1, 0));

        if (previewedAppId == appId)
        {
            platform::hidePreviewSnapshot();
            previewedId.clear();
            previewedAppId.clear();
        }

        std::erase_if(running,
                      [&](const platform::RunningApp& app) { return app.id == appId; });
        publishResults();
    }

    // Enter: open whatever is selected -- with no query that's the previous
    // app, cmd-tab style.
    void activateSelection(std::string_view via)
    {
        if (!panelVisible || filtered.empty())
            return;

        pickItem(filtered[(std::size_t) selected], via, selected);
    }

    // The rows for the query, without contexts closed from the panel that
    // their app hasn't dropped yet.
    std::vector<RudderItem> rankVisibleRows()
    {
        auto rows = rankWithWeb(allItems, query, webSettings(), searchUsageFor(query), recencyLookup());
        closingContexts.removeClosingRows(rows, FrecencyStore::nowMs());
        return rows;
    }

    // Each row's frecency, all decayed to the same moment, and the picks
    // learned for `typed`.
    SearchUsage searchUsageFor(const std::string& typed)
    {
        auto now = FrecencyStore::nowMs();
        auto usage = [this, now](const std::string& key) { return frecency.frecency(key, now); };
        return {usage,
                learnedPicks.findPicksForQuery(typed, now),
                providers.orderContextsByApp({typed, now, frontAppId})};
    }

    // The empty query's recency: the app summoned over on top, then by stamp.
    Recency recencyLookup()
    {
        auto now = MruStore::nowMs();
        return {[this](const std::string& key)
                { return key == frontAppId ? INT64_MAX : mru.lastUsed(key); },
                now,
                frontAppId,
                providers.orderContextsByApp({{}, now, frontAppId})};
    }

    // Enter or a click on a row: what frecency counts. Not a preview, and not
    // the tab or app a favourite turns out to open (openItem from
    // openFavourite), only the row picked. A web row is a fresh query each
    // time, so it isn't counted.
    void pickItem(const RudderItem& item, std::string_view via, int row)
    {
        if (!panelVisible)
            return;

        auto now = FrecencyStore::nowMs();
        logEvent("switcher.pick",
                 {{"via", via},
                  {"row", row},
                  {"kind", item.kind},
                  {"app", item.appId},
                  {"title", item.title},
                  {"query", query},
                  {"edits", visit.queryEdits},
                  {"moves", visit.highlightMoves},
                  {"ms", now - visit.openedAtMs}});

        recordPickUsage(item, now);

        recordPickedPlace(item, now);
        putPreviewedAppsBack(previewUndo.takeUndoBeforeOpening(item));
        openItem(item);
    }

    void putPreviewedAppsBack(const std::vector<std::pair<std::string, std::string>>& contextsToShowAgain)
    {
        for (auto& [appId, contextId]: contextsToShowAgain)
            activateContext(appId, contextId, false);
    }

    void recordPickedPlace(const RudderItem& item, std::int64_t now)
    {
        // The focus tracker was fed nothing while the panel was up. A picked
        // context is where the app's focus goes (already counted); an app or
        // window picked shows whatever its provider last pushed.
        if (item.kind == "context")
            focus.picked(item.appId, frecencyKey(item), now);
        else if (item.kind == "app" || item.kind == "window")
            focus.pushed(item.appId, providers.contextsFor(item.appId), false, now);

        // Apps are stamped when they activate; a favourite and a context
        // here too, under the same key, so they take their place in the
        // recency order (a context's provider may report its focus only
        // after the panel is gone and its app in front).
        if (item.kind == "favourite" || item.kind == "context")
            mru.touch(frecencyKey(item));
    }

    // A web row is a fresh query each time, so it counts for nothing.
    void recordPickUsage(const RudderItem& item, std::int64_t now)
    {
        if (item.kind == "web")
            return;

        if (pickMoves(item, frontAppId, contextsFocusedAtSummon(frontAppId)))
            frecency.touch(frecencyKey(item), now);

        learnedPicks.recordPick(query, frecencyKey(item), now);
    }

    void openItem(const RudderItem& item)
    {
        if (item.kind == "favourite")
        {
            openFavourite(item);
            return;
        }

        if (item.kind == "web")
        {
            openLink(item.url, {}, item.title);
            return;
        }

        // A context goes to its provider as a raising `activate`; the app is
        // activated either way so the context's window comes forward.
        if (auto request = contextRequestFor(item, ContextPhase::commit))
            activateContext(item.appId, request->contextId, request->raise);

        auto app = findRunningNow(item.appId);

        // Not running: Enter is the only thing that launches it. The launch
        // activates it, so focus isn't handed back anywhere on the way out.
        if (!app && !item.path.empty())
        {
            logEvent("open.launch", {{"app", item.appId}, {"title", item.title}});
            quick_window::rememberAppForHandoff(0);
            hidePanel();
            lateRaise.closedOnto(item.appId, uptime());
            platform::launchApp(item.path);
            recordActivation(item.appId);
            return;
        }


        if (!app)
        {
            cancel("app-gone");
            return;
        }

        logEvent("open.app", {{"app", app->id}, {"name", app->name}, {"kind", item.kind}});
        quick_window::rememberAppForHandoff(app->pid);
        hidePanel();
        lateRaise.closedOnto(app->id, uptime());

        // A window row: that exact window, un-minimised if need be.
        if (item.kind != "window" || !platform::focusWindow(*app, item.contextId, true))
            platform::activateApp(*app);

        recordActivation(app->id);
    }

    // Esc / losing focus: put the screen back exactly as it was.
    void cancel(std::string_view via)
    {
        if (!panelVisible)
            return;

        logEvent("switcher.cancel",
                 {{"via", via},
                  {"query", query},
                  {"rows", filtered.size()},
                  {"edits", visit.queryEdits},
                  {"moves", visit.highlightMoves},
                  {"ms", FrecencyStore::nowMs() - visit.openedAtMs}});

        // A preview showed another app, or another window, pane or tab of this
        // one (anything but its own app row): hand focus back to the origin.
        auto previewed = !previewedId.empty() && previewedId != frontAppId;
        hidePanel();

        if (!origin.id.empty())
            lateRaise.closedOnto(origin.id, uptime());

        if (previewed && !origin.id.empty())
        {
            // Rudder is the active app while the panel is up; the origin
            // gets activation back explicitly.
            platform::activateApp(origin);
        }
    }

    void publishResults()
    {
        panel.setModel({filtered,
                        selected,
                        previewWindows,
                        previewShown,
                        labelRowsWithSlotKeys(
                            favourites.slots, bindings.jumpToSlot, filtered)});
        dumpPanel(std::exchange(dumpReason, PanelDumpReason::refresh));
    }

    void dumpPanel(PanelDumpReason reason)
    {
        if (!panelDump.isEnabled())
            return;

        auto providerContexts = std::map<std::string, std::vector<RudderContext>> {};

        if (reason == PanelDumpReason::summon)
        {
            for (auto& entry: providerConnection)
                providerContexts[entry.first] = providers.contextsFor(entry.first);
        }

        panelDump.writePanel(FrecencyStore::nowMs(),
                             reason,
                             query,
                             frontAppId,
                             selected,
                             filtered,
                             [this](const std::string& key) { return mru.lastUsed(key); },
                             providerContexts);
    }

    void publishSettings()
    {
        auto label = [](const std::string& text)
        {
            auto chord = parseChord(text);
            return chord ? displayChord(*chord) : text;
        };

        panel.setSettings({label(bindings.summon),
                           label(bindings.back),
                           label(bindings.cycle),
                           label(bindings.quit),
                           label(bindings.favourite),
                           label(bindings.rename),
                           bindings.quit,
                           bindings.favourite,
                           bindings.rename,
                           bindings.cycle,
                           favouritesPath().str(),
                           permissions::isAccessibilityTrusted(),
                           settingsError});
    }

    static double uptime() { return platform::uptime(); }

    static std::string millis(double seconds)
    {
        char text[32];
        std::snprintf(text, sizeof(text), "%.1f", seconds * 1000.0);
        return text;
    }

    // RUDDER_DEBUG_CAPTURE_PROBE=<n>: summon the panel, post n presses of F20
    // (unbound, types nothing) through the real event taps 100 ms apart,
    // print which got past Rudder's capture and when, then dismiss and quit.
    // With RUDDER_DEBUG_STALL_MS or RUDDER_DEBUG_STALL_TAP_MS it shows a stuck
    // Rudder handing the keyboard back.
    void probeIfAsked()
    {
        auto text = eacp::getEnv("RUDDER_DEBUG_CAPTURE_PROBE");

        if (!text)
            return;

        probeTimer.emplace(
            [this, count = eacp::Strings::parseIntOr(*text)]
            {
                ++probeTicks;

                if (probeTicks == 2)
                    reveal(false, "probe");
                else if (probeTicks == 3)
                {
                    std::fprintf(stderr,
                                 "probe: panel %s, capturing keys %s\n",
                                 panelVisible ? "up" : "down",
                                 capturingKeys ? "yes" : "no");

                    platform::probeKeyFlow(
                        90,
                        count,
                        0.1,
                        [this](const std::string& report)
                        {
                            std::fprintf(stderr, "%s\n", report.c_str());
                            Threads::callAsync([this] { probeDone = true; });
                        });
                }
                else if (probeDone)
                {
                    std::fprintf(stderr,
                                 "probe: done; panel %s, capturing keys %s\n",
                                 panelVisible ? "up" : "down",
                                 capturingKeys ? "yes" : "no");
                    cancel("probe");
                    Apps::quit();
                }
            },
            1);
    }

    std::optional<Threads::Timer> probeTimer;
    int probeTicks = 0;
    bool probeDone = false;

    // RUDDER_SNAPSHOT=<path.png>: save what the panel drew on its first frame
    // -- the real panel's pixels, for a machine where screencapture has no
    // screen-recording grant.
    void snapshotIfAsked()
    {
        auto* path = std::getenv("RUDDER_SNAPSHOT");

        if (path == nullptr)
            return;

        auto target = std::string {path};
        Threads::callAsync(
            [this, target]
            {
                auto image = panel.renderToImage(2.f);

                if (image.isValid())
                    image.save(FilePath {target});
            });
    }

    static constexpr auto keybindingsDoc = "keybindings";

    emberstore::Database durable {emberstore::appDataDirectory("pond", "Rudder"),
                                  emberstore::Durability::Durable};
    emberstore::Database atomic {durable.directory(), emberstore::Durability::Atomic};
    emberstore::Collection<Keybindings> settingsStore {
        durable.collection<Keybindings>("settings")};
    MruStore mru {atomic};
    FrecencyStore frecency {atomic};
    LearnedPickStore learnedPicks {atomic};
    ClosingContexts closingContexts;
    RenameStore renames {durable};
    FocusTracker focus;
    emberstore::Document<FavouriteList> favouritesDocument {favouritesPath()};
    FavouriteList favourites;
    // rudder.json's parse error, if any: the footer's standing message.
    std::string favouritesError;
    std::optional<emberstore::FileWatcher> favouritesWatcher;
    BackStack backStack;
    ContextProviders providers;
    Keybindings bindings;

    std::optional<GlobalHotKey> summonKey;
    std::optional<GlobalHotKey> backKey;
    std::optional<GlobalHotKey> cycleKey;
    SlotHotKeys slotHotKeys {[this](const SlotPress& press)
                             { pressSlotChord(press); }};
    CycleGesture cycleGesture;
    bool capturing = false;

    bool panelVisible = false;
    std::string settingsError;
    std::string frontAppId;
    std::string query;
    std::string previewedId;
    std::string previewedAppId;
    std::vector<std::string> previewWindows;
    bool previewShown = false;
    bool screenRecordingCheckedThisSummon = false;
    bool screenRecordingAllowed = false;
    std::vector<platform::RunningApp> running;
    std::vector<RudderItem> installedItems;
    std::map<std::string, std::string> installedPaths;
    std::vector<RudderItem> allItems;
    std::vector<RudderItem> filtered;
    int selected = 0;
    Image noIcon;
    double hotkeyTime = 0.0;
    double summonUptime = 0.0;
    bool summonModifiersMayBeHeld = false;
    platform::RunningApp origin;
    bool capturingKeys = false;
    std::optional<RudderItem> pendingPreview;
    SwitcherVisit visit;
    LateRaiseGuard lateRaise;
    PreviewUndo previewUndo;
    std::map<std::string, std::string> focusedAtSummon;

    platform::ContextServer contextServer;
    std::map<int, std::string> connectionApps;
    std::map<int, protocol::Hello> connectionHellos;
    std::map<std::string, int> providerConnection;
    // The app in front as Rudder last saw it activate with the panel hidden.
    std::string frontAppIdWhileHidden;
    PanelDump panelDump {getPanelDumpDirectory()};
    PanelDumpReason dumpReason = PanelDumpReason::refresh;
    std::optional<Threads::Timer> accessibilityPoll;

    TrayIcon tray;
    PanelView panel;
    Window window {panel, panelWindowOptions()};
};

namespace
{
// `Rudder --snapshot <dir>`: render the panel with no window -- the switcher
// over the apps running now, then the unlock overlay -- to panel.png and
// unlock.png. Real pixels from the real views, for docs, on a machine where
// screencapture has no screen-recording grant.
int snapshot(const std::string& directory)
{
    return Apps::run(
        [directory]
        {
            auto panel = PanelView {};
            auto items = std::vector<RudderItem> {};
            auto apps = platform::runningApps();
            auto front = platform::frontmostApp();

            for (auto& app: apps)
            {
                auto item = RudderItem {};
                item.id = item.appId = app.id;
                item.title = app.name;
                item.subtitle = app.id == front.id ? "Current" : "";
                items.push_back(std::move(item));
            }

            panel.iconFor = [&](const std::string& id) -> const Image&
            {
                static const auto none = Image {};

                for (auto& app: apps)
                    if (app.id == id)
                        return platform::appIcon(app);

                return none;
            };

            panel.setBounds({0.f, 0.f, 640.f, 420.f});
            panel.resized();
            panel.setSettings({"⌥Space",
                               "⌥`",
                               "⌃Tab",
                               "⌃Q",
                               "⌘D",
                               "⌃R",
                               "control+q",
                               "command+d",
                               "control+r",
                               "control+tab",
                               "",
                               true,
                               {}});

            auto selected = items.size() > 1 ? 1 : 0;
            auto windows = selected < (int) apps.size()
                               ? platform::windowTitles(apps[(std::size_t) selected])
                               : std::vector<std::string> {};
            panel.setModel({items, selected, windows, !windows.empty()});

            auto save = [&](const std::string& name)
            {
                panel.renderToImage(2.f);
                auto image = panel.renderToImage(2.f);

                if (image.isValid())
                    image.save(FilePath {directory + "/" + name});
            };

            save("panel.png");
            panel.setPermissionsResettable(permissions::canResetPermissions());
            panel.setAccessibilityGate(true);
            save("unlock.png");
        });
}
// The exit code of a command-line run that never starts the app: the crash
// handler, `crashes`, `--snapshot` or `--reset-permissions`.
std::optional<int> runCommandIfRequested(int argc, char* argv[])
{
    if (auto handlerExitCode = pondcrashreports::runCrashHandlerIfRequested(argc, argv))
        return handlerExitCode;

    if (auto crashesExitCode = pondcrashreports::runCrashesCommandIfRequested(
            {.appName = "Rudder"}, argc, argv))
        return crashesExitCode;

    if (argc == 3 && std::string {argv[1]} == "--snapshot")
        return snapshot(argv[2]);

    if (argc >= 2 && std::string {argv[1]} == "--reset-permissions")
        return permissions::resetPermissionsFromCommandLine({argv + 2, argv + argc});

    return std::nullopt;
}
} // namespace

int main(int argc, char* argv[])
{
    if (auto commandExitCode = runCommandIfRequested(argc, argv))
        return *commandExitCode;

    auto& claim = getRunningInstanceClaim();

    if (!claim.isTheRunningInstance()
        && claim.handOverToRunningInstance(pondapp::getLaunchArguments(argc, argv)))
        return pondapp::exitCodeAnotherInstanceIsRunning;

    pondcrashreports::startCrashReports(
        {.appName = "Rudder", .release = pond::getVersionString()}, argc, argv);

    replaceRenamedAppIdsInStores();
    return Apps::run<RudderApp>(argc, argv);
}
