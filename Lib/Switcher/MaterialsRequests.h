#pragma once

#include <optional>
#include <set>
#include <string>

namespace rudder
{
// The provider app to ask for fresh ranking materials when `activatedAppId`
// comes to the front: the app it replaced, when that one is a connected
// provider. A summon from any other app then orders that provider's rows as
// they were when Jamie left it, without waiting for the summon's own request.
std::optional<std::string> findProviderThatLeftTheFront(const std::string& previousFrontAppId,
                                                        const std::string& activatedAppId,
                                                        const std::set<std::string>& providerAppIds);
} // namespace rudder
