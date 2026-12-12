// Phase-1 acceptance mod. Uses only the Core API: no Preloader, no addresses.
//
//   * the item itself lives in packs/behavior_pack (data, not C++);
//   * ItemRegisteredEvent confirms the game constructed it;
//   * ItemUseEvent logs "Item used: <item_id>, player: <name>".

#include <algorithm>
#include <string>
#include <vector>

#include <fmt/ranges.h>

#include <core/Core.hpp>

namespace {

class ItemDemo final : public core::Mod {
public:
    bool load() override {
        mConfig.load();
        mDeclared = core::items::declaredItems((core::paths::resourcesDir() / "behavior_pack").string());
        core::log().info("Declared by the bundled behavior pack: [{}]", fmt::join(mDeclared, ", "));
        return true;
    }

    bool enable() override {
        const bool cancelProbe = mConfig.get<bool>("cancelProbeUse", false);

        mItemRegistered = core::ListenerHandle(core::subscribe<core::ItemRegisteredEvent>(
            [this](core::ItemRegisteredEvent& e) {
                if (std::find(mDeclared.begin(), mDeclared.end(), e.itemId) != mDeclared.end()) {
                    core::log().info("Item registry: {} is registered (numeric id {}, {} items seen)", e.itemId,
                                     e.numericId, core::items::registeredCount());
                }
            }));

        mItemUsed = core::ListenerHandle(core::subscribe<core::ItemUseEvent>(
            [this, cancelProbe](core::ItemUseEvent& e) {
                const bool ours = std::find(mDeclared.begin(), mDeclared.end(), e.itemId) != mDeclared.end();
                // Cancel on both sides: the server copy decides the real effect.
                if (ours && cancelProbe) e.cancel();
                // In a local world every tap also reaches the integrated
                // server's copy of the player; log the client-side event only.
                if (e.side == core::LogicSide::Server) return;
                core::log().info("Item used: {}, player: {}", e.itemId.empty() ? "<unknown>" : e.itemId,
                                 e.playerName.empty() ? "<unknown>" : e.playerName);
            }));

        const auto net = core::net::sendPacket({});
        core::log().info("Network seam: sendPacket -> {} ({})", core::toString(net.code()), net.message());
        return true;
    }

    bool disable() override {
        mItemUsed.reset();
        mItemRegistered.reset();
        return true;
    }

private:
    core::config::ConfigFile mConfig{core::config::Json{
        {"version", 1},
        // Cancels the native use of the demo item (shows cancellable events).
        {"cancelProbeUse", false},
    }};
    std::vector<std::string> mDeclared;
    core::ListenerHandle mItemRegistered;
    core::ListenerHandle mItemUsed;
};

}  // namespace

CORE_REGISTER_MOD(ItemDemo)
