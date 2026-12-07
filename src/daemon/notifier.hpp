#pragma once

#include <sdbus-c++/sdbus-c++.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pomo {

// org.freedesktop.Notifications client. Keeps replacing its own last notification
// and reports clicks on action buttons.
class Notifier {
public:
    using ActionFn = std::function<void(const std::string& action)>;

    Notifier(sdbus::IConnection& conn, ActionFn on_action);
    void show(const std::string& summary, const std::string& body, const std::string& icon,
              const std::vector<std::pair<std::string, std::string>>& actions, int32_t timeout_ms);

private:
    std::unique_ptr<sdbus::IProxy> proxy_;
    ActionFn on_action_;
    uint32_t last_id_ = 0;
};

}  // namespace pomo
