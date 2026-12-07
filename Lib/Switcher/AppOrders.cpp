#include "AppOrders.h"

#include <CowTermPalette/RankingMaterials.h>
#include <GrazerPalette/RankingMaterials.h>

#include <CowTermPalette/HostLabel.h>
#include <Miro/Reflection/Serialize.h>

#include <string_view>

namespace rudder
{
namespace
{
constexpr auto grazerPageContextPrefix = std::string_view {"url:"};
constexpr auto cowTermSessionContextPrefix = std::string_view {"session:"};
constexpr auto cowTermPlaceContextPrefix = std::string_view {"place:"};

RudderContext makeGrazerContext(const GoItem& row, std::optional<std::int64_t> currentTabId)
{
    auto isTab = row.tabId >= 0;
    auto context = RudderContext {};
    context.id = isTab ? std::to_string(row.tabId) : std::string {grazerPageContextPrefix} + row.url;
    context.title = row.title;
    context.subtitle = row.url;
    context.url = row.url;
    context.open = isTab;
    context.focused = isTab && currentTabId == row.tabId;
    context.onlyInHistory = row.kind == GoKind::history;
    return context;
}

std::optional<std::int64_t> findCurrentTabId(const std::vector<grazer::PaletteTab>& tabs)
{
    for (auto& tab: tabs)
        if (tab.isCurrent)
            return tab.tabId;

    return std::nullopt;
}

grazer::PaletteRankingMaterials removeCurrentTabMark(grazer::PaletteRankingMaterials materials)
{
    for (auto& tab: materials.tabs)
        tab.isCurrent = false;

    return materials;
}

std::string describeCowTermRow(const term::PaletteItem& row)
{
    if (row.host.empty())
        return row.detail;

    return term::remote::getHostLabel(row.host) + " · " + row.detail;
}

RudderContext makeCowTermContext(const term::PaletteItem& row)
{
    auto isSession = term::isSessionItem(row);
    auto prefix = isSession ? cowTermSessionContextPrefix : cowTermPlaceContextPrefix;
    auto context = RudderContext {};
    context.id = std::string {prefix} + row.key;
    context.title = row.label;
    context.subtitle = describeCowTermRow(row);
    context.open = isSession && !row.unavailable;

    if (row.host.empty())
        context.path = row.key;

    return context;
}

std::vector<RudderContext> orderContexts(const grazer::PaletteRankingMaterials& materials,
                                         const OrderingRequest& request,
                                         std::optional<std::int64_t> currentTabId)
{
    auto contexts = std::vector<RudderContext> {};

    for (auto& row: grazer::orderPalettePages(materials, request.query, request.nowMs))
        contexts.push_back(makeGrazerContext(row, currentTabId));

    return contexts;
}

std::vector<RudderContext> orderContexts(const term::PaletteRankingMaterials& materials,
                                         const OrderingRequest& request)
{
    auto contexts = std::vector<RudderContext> {};

    for (auto& row: term::orderPaletteItemsFromMaterials(materials, request.query, request.nowMs))
        contexts.push_back(makeCowTermContext(row));

    return contexts;
}

// Grazer marks its focused tab current even with another app in front; only
// over Grazer itself should that tab sink.
AppOrdering makeGrazerOrdering(const std::string& appId, const protocol::RankingMaterials& reply)
{
    auto materials = Miro::createFromJSON<grazer::PaletteRankingMaterials>(reply.materials);
    auto currentTabId = findCurrentTabId(materials.tabs);
    auto materialsWithNoCurrentTab = removeCurrentTabMark(materials);

    return [appId,
            currentTabId,
            materials = std::move(materials),
            materialsWithNoCurrentTab = std::move(materialsWithNoCurrentTab)](const OrderingRequest& request)
    {
        if (request.frontAppId == appId)
            return orderContexts(materials, request, currentTabId);

        return orderContexts(materialsWithNoCurrentTab, request, currentTabId);
    };
}

AppOrdering makeCowTermOrdering(const protocol::RankingMaterials& reply)
{
    auto materials = Miro::createFromJSON<term::PaletteRankingMaterials>(reply.materials);

    return [materials = std::move(materials)](const OrderingRequest& request)
    { return orderContexts(materials, request); };
}
} // namespace

std::optional<AppOrdering> readAppOrdering(const std::string& appId,
                                           const protocol::RankingMaterials& reply)
{
    if (reply.ordering == grazer::paletteRankingMaterialsName)
        return makeGrazerOrdering(appId, reply);

    if (reply.ordering == term::paletteRankingMaterialsName)
        return makeCowTermOrdering(reply);

    return std::nullopt;
}
} // namespace rudder
