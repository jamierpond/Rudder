#pragma once

#include "Items.h"

#include <RudderProtocol.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rudder
{
// The typed text and the moment an app's rows are ordered for.
//
// An app's own ordering of its rows, run on the ranking materials it handed
// Rudder: the same PondDev function the app's palette runs. Its rows come
// back as contexts Rudder lists and activates: a Grazer tab keeps its tab id,
// any other Grazer page is "url:<url>"; a CowTerm session is "session:<key>",
// a project "place:<key>".
//
// `frontAppId` is the app the panel was summoned over. Only there does the
// app's current tab or pane sink below its other rows, as in its own
// palette; summoned over any other app, it is ordered like any other row, by
// when it was last viewed.
struct OrderingRequest
{
    std::string query;
    std::int64_t nowMs = 0;
    std::string frontAppId;
};

using AppOrdering = std::function<std::vector<RudderContext>(const OrderingRequest& request)>;

// The ordering of the app `appId` from its reply; nothing for an ordering
// Rudder doesn't know.
std::optional<AppOrdering> readAppOrdering(const std::string& appId,
                                           const protocol::RankingMaterials& reply);

// Each app's rows for the typed text in its own order, by app id.
using AppOrderedContexts = std::map<std::string, std::vector<RudderContext>>;
} // namespace rudder
