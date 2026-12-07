#include "notifier.hpp"

#include <map>
#include <print>

namespace pomo {

namespace {
constexpr const char* kIface = "org.freedesktop.Notifications";
}

Notifier::Notifier(sdbus::IConnection& conn, ActionFn on_action) : on_action_(std::move(on_action)) {
    proxy_ = sdbus::createProxy(conn, sdbus::ServiceName{"org.freedesktop.Notifications"},
                                sdbus::ObjectPath{"/org/freedesktop/Notifications"});
    proxy_->uponSignal("ActionInvoked").onInterface(kIface).call([this](uint32_t id, std::string action) {
        if (id == last_id_ && action != "default") on_action_(action);
    });
}

void Notifier::show(const std::string& summary, const std::string& body, const std::string& icon,
                    const std::vector<std::pair<std::string, std::string>>& actions, int32_t timeout_ms) {
    std::vector<std::string> flat;
    for (const auto& [key, label] : actions) {
        flat.push_back(key);
        flat.push_back(label);
    }
    std::map<std::string, sdbus::Variant> hints{
        {"urgency", sdbus::Variant(uint8_t{1})},
        {"category", sdbus::Variant(std::string("x-pomo"))},
    };
    proxy_->callMethodAsync("Notify")
        .onInterface(kIface)
        .withArguments(std::string("Pomodoro"), last_id_, icon, summary, body, flat, hints, timeout_ms)
        .uponReplyInvoke([this](std::optional<sdbus::Error> err, uint32_t id) {
            if (err) std::println(stderr, "pomod: notification failed: {}", err->getMessage());
            else last_id_ = id;
        });
}

}  // namespace pomo
