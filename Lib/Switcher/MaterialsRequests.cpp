#include "MaterialsRequests.h"

namespace rudder
{
std::optional<std::string> findProviderThatLeftTheFront(const std::string& previousFrontAppId,
                                                        const std::string& activatedAppId,
                                                        const std::set<std::string>& providerAppIds)
{
    if (previousFrontAppId == activatedAppId || !providerAppIds.contains(previousFrontAppId))
        return std::nullopt;

    return previousFrontAppId;
}
} // namespace rudder
