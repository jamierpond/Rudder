#include <MaterialsRequests.h>

#include <NanoTest/NanoTest.h>

using namespace nano;
using namespace rudder;

namespace
{
constexpr auto grazerId = "audio.pond.grazer";
constexpr auto cowTermId = "audio.pond.cowterm";
constexpr auto notesId = "com.example.notes";

const std::set<std::string> connectedProviders {grazerId, cowTermId};
} // namespace

auto tLeavingProviderIsAsked = test("MaterialsRequests/a provider app that leaves the front is asked for its materials") = []
{
    check(findProviderThatLeftTheFront(grazerId, cowTermId, connectedProviders) == std::optional<std::string> {grazerId});
    check(findProviderThatLeftTheFront(cowTermId, notesId, connectedProviders) == std::optional<std::string> {cowTermId});
};

auto tLeavingOtherAppIsNotAsked = test("MaterialsRequests/an app that isn't a connected provider is never asked") = []
{
    check(!findProviderThatLeftTheFront(notesId, grazerId, connectedProviders));
    check(!findProviderThatLeftTheFront(grazerId, notesId, {cowTermId}), "Grazer quit or never connected");
};

auto tNoChangeIsNotAsked = test("MaterialsRequests/the same app activating again, or the first activation Rudder sees, asks nothing") = []
{
    check(!findProviderThatLeftTheFront(grazerId, grazerId, connectedProviders));
    check(!findProviderThatLeftTheFront({}, grazerId, connectedProviders));
};
