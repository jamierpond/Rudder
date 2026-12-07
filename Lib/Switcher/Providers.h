#pragma once

#include "AppOrders.h"
#include "Items.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace rudder
{
// What a provider app says first on the context socket: `hello {app,
// bundleId, pid}`.
struct ProviderHello
{
    std::string app;
    std::string bundleId;
    std::int64_t pid = 0;

    MIRO_REFLECT(app, bundleId, pid)
};

// One provider's own ordering of its rows (AppOrdering), by its app id.
struct ProviderOrdering
{
    std::string appId;
    AppOrdering ordering;
};

// Every connected provider and the contexts it last pushed, keyed by app id
// (the bundle id -- the same id the panel's app rows carry). The socket layer
// to come feeds this: hello -> connect, `contexts [...]` -> setContexts, the
// connection closing -> disconnect. `send` is that connection's way back, for
// `activate {contextId, raise}`; `sendClose` is for `close {contextId}`, and
// left empty for an app that doesn't close contexts (no canClose in its hello).
class ContextProviders
{
public:
    using SendActivate = std::function<void(const std::string& contextId, bool raise)>;
    using SendClose = std::function<void(const std::string& contextId)>;

    void connect(const ProviderHello& hello, SendActivate send, SendClose sendClose = {});
    void setContexts(const std::string& appId, std::vector<RudderContext> contexts);
    void disconnect(const std::string& appId);

    const std::vector<RudderContext>& contextsFor(const std::string& appId) const;

    // The app's own ordering, from the ranking materials it last answered
    // with; it stays until the next answer or the app goes away.
    void setAppOrdering(ProviderOrdering ordering);

    // Each app that answered with ranking materials: its rows for the typed
    // text in its own order.
    AppOrderedContexts orderContextsByApp(const OrderingRequest& request) const;

    // Each provider's focused context (the one it pushed with focused: true),
    // by app id; providers that marked none are left out.
    std::map<std::string, std::string> focusedContexts() const;

    // Asks the owning app to switch to the context, and with `raise` to
    // bring itself forward too. Any id goes, pushed or not: rows listed from
    // the app's own ordering (a CowTerm session, a Grazer history page) are
    // never pushed. False when no provider is connected for it (the caller
    // then just activates the app).
    bool activate(const std::string& appId,
                  const std::string& contextId,
                  bool raise = true) const;

    // Asks the owning app to close one of its open contexts. False when it
    // can't: no provider, one that doesn't close contexts, or a context it
    // didn't push as open. The context goes when the app's next push leaves
    // it out.
    bool close(const std::string& appId, const std::string& contextId) const;

    // Fired after any change, so an open panel can re-rank.
    std::function<void()> onChanged = [] {};

private:
    struct Provider
    {
        ProviderHello hello;
        SendActivate send;
        SendClose sendClose;
        std::vector<RudderContext> contexts;
        AppOrdering ordering;
    };

    std::map<std::string, Provider> providers;
};

// What the panel asks a context's provider: a preview only switches the app
// to it (raise false; Rudder raises the app itself, and only while the row
// stays selected), Enter switches and raises. Nothing for rows that aren't a
// provider's context, and never a preview of a place that isn't open yet.
enum class ContextPhase
{
    preview,
    commit,
};

struct ContextRequest
{
    std::string contextId;
    bool raise = true;

    bool operator==(const ContextRequest&) const = default;
};

std::optional<ContextRequest> contextRequestFor(const RudderItem& item, ContextPhase phase);

// A preview really switches a provider app to the previewed context, so the
// panel closing by any route (Esc, a pick, a click outside) puts every app a
// preview moved back on the context it said was focused when the panel
// opened, unless the pick is one of that app's own contexts. An app that
// marked none can't be put back and stays on the last previewed context.
class PreviewUndo
{
public:
    // A summon: the providers' focused contexts at that moment.
    void reset(std::map<std::string, std::string> focusedAtSummon);

    // A preview switched `appId` to one of its contexts.
    void previewed(const std::string& appId);

    // The panel closing with nothing picked: {appId, contextId} to send as
    // preview (non-raising) activates. Taking it clears it, so none goes twice.
    std::vector<std::pair<std::string, std::string>> takeUndo();

    // The panel closing onto `picked`: as takeUndo, except the app `picked`
    // is a context of, which the pick moves itself. Sent before anything the
    // pick opens, so a tab it opens in a previewed app ends up showing.
    std::vector<std::pair<std::string, std::string>> takeUndoBeforeOpening(const RudderItem& picked);

private:
    std::map<std::string, std::string> focused;
    std::set<std::string> moved;
};

// A preview's activation can land late: a provider built before previews
// stopped raising still raises its app on one, and macOS holds such an
// activation until Rudder lets go of the screen -- so it lands just after
// Enter, on top of the app the user picked. After the panel closes, the
// first activation of a previewed app (other than the target) within
// `window` seconds is a stale preview: the caller puts the target back in
// front, once.
class LateRaiseGuard
{
public:
    static constexpr double window = 0.75;

    // A summon: forget the last panel's previews.
    void reset();

    // The panel previewed one of `appId`'s rows.
    void previewed(const std::string& appId);

    // The panel closed onto `targetAppId` (Enter, or Esc back to the
    // origin) at `now`.
    void closedOnto(const std::string& targetAppId, double now);

    // An app activated at `now` with the panel closed: the app to put back
    // in front when it's a stale preview, else nothing.
    std::optional<std::string> activated(const std::string& appId, double now);

private:
    std::set<std::string> previewedApps;
    std::string target;
    double deadline = 0.0;
};
} // namespace rudder
