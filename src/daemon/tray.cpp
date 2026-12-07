#include "tray.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <print>
#include <unistd.h>

namespace pomo {

namespace {

constexpr const char *kItemIface = "org.kde.StatusNotifierItem";
constexpr const char *kMenuIface = "com.canonical.dbusmenu";
constexpr const char *kItemPath = "/StatusNotifierItem";
constexpr const char *kMenuPath = "/MenuBar";
constexpr const char *kWatcher = "org.kde.StatusNotifierWatcher";
constexpr int kIconSteps = 60;

enum MenuId : int32_t {
  Toggle = 1,
  Skip,
  Reset,
  Stop,
  Sep1,
  Today,
  Durations,
  Sep2,
  Quit
};

} // namespace

Tray::Tray(sdbus::IConnection &conn, CommandFn on_command)
    : conn_(conn), on_command_(std::move(on_command)) {
  bus_name_ = std::format("org.kde.StatusNotifierItem-{}-1", getpid());
  conn_.requestName(sdbus::ServiceName{bus_name_});

  item_ = sdbus::createObject(conn_, sdbus::ObjectPath{kItemPath});
  item_
      ->addVTable(
          sdbus::registerProperty("Category").withGetter([] {
            return std::string("ApplicationStatus");
          }),
          sdbus::registerProperty("Id").withGetter(
              [] { return std::string("pomo"); }),
          sdbus::registerProperty("Title").withGetter(
              [] { return std::string("Pomodoro"); }),
          sdbus::registerProperty("Status").withGetter(
              [] { return std::string("Active"); }),
          sdbus::registerProperty("WindowId").withGetter([] {
            return int32_t{0};
          }),
          sdbus::registerProperty("IconName").withGetter([] {
            return std::string();
          }),
          sdbus::registerProperty("IconThemePath").withGetter([] {
            return std::string();
          }),
          sdbus::registerProperty("IconPixmap").withGetter([this] {
            return icon_;
          }),
          sdbus::registerProperty("OverlayIconName").withGetter([] {
            return std::string();
          }),
          sdbus::registerProperty("OverlayIconPixmap").withGetter([] {
            return Pixmaps{};
          }),
          sdbus::registerProperty("AttentionIconName").withGetter([] {
            return std::string();
          }),
          sdbus::registerProperty("AttentionIconPixmap").withGetter([] {
            return Pixmaps{};
          }),
          sdbus::registerProperty("AttentionMovieName").withGetter([] {
            return std::string();
          }),
          sdbus::registerProperty("ToolTip").withGetter([this] {
            return ToolTip{std::string(), Pixmaps{}, view_.tip_title,
                           view_.tip_body};
          }),
          sdbus::registerProperty("ItemIsMenu").withGetter([] {
            return false;
          }),
          sdbus::registerProperty("Menu").withGetter(
              [] { return sdbus::ObjectPath{kMenuPath}; }),
          sdbus::registerMethod("Activate")
              .withInputParamNames("x", "y")
              .implementedAs(
                  [this](int32_t, int32_t) { on_command_("toggle"); }),
          sdbus::registerMethod("SecondaryActivate")
              .withInputParamNames("x", "y")
              .implementedAs([this](int32_t, int32_t) { on_command_("skip"); }),
          sdbus::registerMethod("ContextMenu")
              .withInputParamNames("x", "y")
              .implementedAs([](int32_t, int32_t) {}),
          sdbus::registerMethod("Scroll")
              .withInputParamNames("delta", "orientation")
              .implementedAs([](int32_t, std::string) {}),
          sdbus::registerSignal("NewTitle"), sdbus::registerSignal("NewIcon"),
          sdbus::registerSignal("NewAttentionIcon"),
          sdbus::registerSignal("NewOverlayIcon"),
          sdbus::registerSignal("NewToolTip"),
          sdbus::registerSignal("NewStatus")
              .withParameters<std::string>("status"))
      .forInterface(kItemIface);

  menu_ = sdbus::createObject(conn_, sdbus::ObjectPath{kMenuPath});
  menu_
      ->addVTable(
          sdbus::registerProperty("Version").withGetter(
              [] { return uint32_t{3}; }),
          sdbus::registerProperty("TextDirection").withGetter([] {
            return std::string("ltr");
          }),
          sdbus::registerProperty("Status").withGetter(
              [] { return std::string("normal"); }),
          sdbus::registerProperty("IconThemePath").withGetter([] {
            return std::vector<std::string>{};
          }),
          sdbus::registerMethod("GetLayout")
              .withInputParamNames("parentId", "recursionDepth",
                                   "propertyNames")
              .withOutputParamNames("revision", "layout")
              .implementedAs([this](int32_t parent, int32_t depth,
                                    std::vector<std::string>) {
                return std::tuple<uint32_t, MenuNode>(revision_,
                                                      layout(parent, depth));
              }),
          sdbus::registerMethod("GetGroupProperties")
              .withInputParamNames("ids", "propertyNames")
              .withOutputParamNames("properties")
              .implementedAs([this](std::vector<int32_t> ids,
                                    std::vector<std::string>) {
                std::vector<sdbus::Struct<int32_t, MenuProps>> out;
                for (auto &it : menu_items())
                  if (ids.empty() || std::ranges::find(ids, it.id) != ids.end())
                    out.push_back(
                        sdbus::Struct<int32_t, MenuProps>{it.id, it.props});
                return out;
              }),
          sdbus::registerMethod("GetProperty")
              .withInputParamNames("id", "name")
              .withOutputParamNames("value")
              .implementedAs(
                  [this](int32_t id, std::string name) -> sdbus::Variant {
                    for (auto &it : menu_items())
                      if (it.id == id)
                        if (auto p = it.props.find(name); p != it.props.end())
                          return p->second;
                    throw sdbus::Error(
                        sdbus::Error::Name{"com.canonical.dbusmenu.Error"},
                        "unknown item or property");
                  }),
          sdbus::registerMethod("Event")
              .withInputParamNames("id", "eventId", "data", "timestamp")
              .implementedAs([this](int32_t id, std::string event,
                                    sdbus::Variant, uint32_t) {
                if (event == "clicked")
                  activate(id);
              }),
          sdbus::registerMethod("EventGroup")
              .withInputParamNames("events")
              .withOutputParamNames("idErrors")
              .implementedAs(
                  [this](std::vector<sdbus::Struct<int32_t, std::string,
                                                   sdbus::Variant, uint32_t>>
                             events) {
                    for (auto &e : events)
                      if (std::get<1>(e) == "clicked")
                        activate(std::get<0>(e));
                    return std::vector<int32_t>{};
                  }),
          sdbus::registerMethod("AboutToShow")
              .withInputParamNames("id")
              .withOutputParamNames("needUpdate")
              .implementedAs([](int32_t) { return false; }),
          sdbus::registerMethod("AboutToShowGroup")
              .withInputParamNames("ids")
              .withOutputParamNames("updatesNeeded", "idErrors")
              .implementedAs([](std::vector<int32_t>) {
                return std::tuple<std::vector<int32_t>, std::vector<int32_t>>{};
              }),
          sdbus::registerSignal("ItemsPropertiesUpdated")
              .withParameters<std::vector<sdbus::Struct<int32_t, MenuProps>>,
                              std::vector<sdbus::Struct<
                                  int32_t, std::vector<std::string>>>>(
                  "updatedProps", "removedProps"),
          sdbus::registerSignal("LayoutUpdated")
              .withParameters<uint32_t, int32_t>("revision", "parent"),
          sdbus::registerSignal("ItemActivationRequested")
              .withParameters<int32_t, uint32_t>("id", "timestamp"))
      .forInterface(kMenuIface);

  watcher_ = sdbus::createProxy(conn_, sdbus::ServiceName{kWatcher},
                                sdbus::ObjectPath{"/StatusNotifierWatcher"});

  // Re-register whenever a tray host (e.g. Waybar) (re)starts.
  conn_.addMatch(
      "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop."
      "DBus',"
      "member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'",
      [this](sdbus::Message msg) {
        std::string name, old_owner, new_owner;
        msg >> name >> old_owner >> new_owner;
        if (!new_owner.empty())
          register_item();
      });

  register_item();
}

void Tray::register_item() {
  watcher_->callMethodAsync("RegisterStatusNotifierItem")
      .onInterface(kWatcher)
      .withArguments(bus_name_)
      .uponReplyInvoke([](std::optional<sdbus::Error> err) {
        if (err)
          std::println(stderr, "pomod: tray host not available yet ({})",
                       err->getName());
      });
}

std::vector<Tray::MenuItem> Tray::menu_items() const {
  auto item = [](int32_t id, const std::string &label, bool enabled = true) {
    return MenuItem{id, MenuProps{{"label", sdbus::Variant(label)},
                                  {"enabled", sdbus::Variant(enabled)},
                                  {"visible", sdbus::Variant(true)}}};
  };
  auto separator = [](int32_t id) {
    return MenuItem{
        id, MenuProps{{"type", sdbus::Variant(std::string("separator"))},
                      {"visible", sdbus::Variant(true)}}};
  };
  return {
      item(Toggle, view_.toggle_label),
      item(Skip, view_.skip_label),
      item(Reset, "Restart phase", view_.can_reset),
      item(Stop, "Reset cycle"),
      separator(Sep1),
      item(Today, view_.today_label, false),
      item(Durations, view_.durations_label, false),
      separator(Sep2),
      item(Quit, "Quit"),
  };
}

Tray::MenuNode Tray::layout(int32_t parent, int32_t depth) const {
  const auto items = menu_items();
  if (parent == 0) {
    std::vector<sdbus::Variant> children;
    if (depth != 0)
      for (const auto &it : items)
        children.emplace_back(MenuNode{it.id, it.props, {}});
    return MenuNode{
        0,
        MenuProps{{"children-display", sdbus::Variant(std::string("submenu"))}},
        std::move(children)};
  }
  for (const auto &it : items)
    if (it.id == parent)
      return MenuNode{it.id, it.props, {}};
  return MenuNode{parent, MenuProps{}, {}};
}

std::string Tray::menu_signature() const {
  return std::format("{}|{}|{}|{}|{}", view_.toggle_label, view_.skip_label,
                     view_.can_reset, view_.today_label, view_.durations_label);
}

void Tray::activate(int32_t id) {
  switch (id) {
  case Toggle:
    on_command_("toggle");
    break;
  case Skip:
    on_command_("skip");
    break;
  case Reset:
    on_command_("reset");
    break;
  case Stop:
    on_command_("stop");
    break;
  case Quit:
    on_command_("quit");
    break;
  default:
    break;
  }
}

void Tray::update(const TrayView &v) {
  const bool tooltip_changed =
      v.tip_title != view_.tip_title || v.tip_body != view_.tip_body;
  view_ = v;

  const int step = static_cast<int>(
      std::lround(std::clamp(v.fraction, 0.0, 1.0) * kIconSteps));
  if (first_update_ || v.rgb != icon_rgb_ || v.mode != icon_mode_ ||
      step != icon_step_) {
    icon_rgb_ = v.rgb;
    icon_mode_ = v.mode;
    icon_step_ = step;
    icon_ = render_icon(v.rgb, static_cast<double>(step) / kIconSteps, v.mode);
    if (!first_update_)
      item_->emitSignal("NewIcon").onInterface(kItemIface);
  }
  if (tooltip_changed && !first_update_)
    item_->emitSignal("NewToolTip").onInterface(kItemIface);

  if (auto sig = menu_signature(); sig != menu_sig_) {
    menu_sig_ = std::move(sig);
    ++revision_;
    if (!first_update_)
      menu_->emitSignal("LayoutUpdated")
          .onInterface(kMenuIface)
          .withArguments(revision_, int32_t{0});
  }
  first_update_ = false;
}

} // namespace pomo
