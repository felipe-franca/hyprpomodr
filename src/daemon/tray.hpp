#pragma once

#include <sdbus-c++/sdbus-c++.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "icon.hpp"

namespace pomo {

struct TrayView {
    uint32_t rgb = 0xE5534B;
    double fraction = 1.0;  // remaining / duration
    IconMode mode = IconMode::Ready;
    std::string tip_title;
    std::string tip_body;
    std::string toggle_label;
    std::string skip_label;
    std::string today_label;
    std::string durations_label;
    bool can_reset = false;
};

// StatusNotifierItem (org.kde.StatusNotifierItem) with a com.canonical.dbusmenu menu,
// implemented directly on sdbus-c++. Works with Waybar's "tray" module.
// Left click: toggle. Middle click: skip. Right click: menu.
class Tray {
public:
    using CommandFn = std::function<void(const std::string& command)>;

    Tray(sdbus::IConnection& conn, CommandFn on_command);
    void update(const TrayView& view);

private:
    using MenuProps = std::map<std::string, sdbus::Variant>;
    using MenuNode = sdbus::Struct<int32_t, MenuProps, std::vector<sdbus::Variant>>;
    using ToolTip = sdbus::Struct<std::string, Pixmaps, std::string, std::string>;
    struct MenuItem {
        int32_t id;
        MenuProps props;
    };

    std::vector<MenuItem> menu_items() const;
    MenuNode layout(int32_t parent, int32_t depth) const;
    std::string menu_signature() const;
    void activate(int32_t id);
    void register_item();

    sdbus::IConnection& conn_;
    CommandFn on_command_;
    std::string bus_name_;
    std::unique_ptr<sdbus::IObject> item_;
    std::unique_ptr<sdbus::IObject> menu_;
    std::unique_ptr<sdbus::IProxy> watcher_;

    TrayView view_;
    Pixmaps icon_;
    uint32_t icon_rgb_ = 0;
    IconMode icon_mode_ = IconMode::Ready;
    int icon_step_ = -1;
    uint32_t revision_ = 1;
    std::string menu_sig_;
    bool first_update_ = true;
};

}  // namespace pomo
