#include "RoomInfoPanel.h"
#include "html_spans.h"
#include "icons.h"
#include "media_utils.h"
#include "power_level_presets.h"
#include "settings/bcp47_languages.h"

#include "tk/i18n.h"
#include "tk/pill.h" // tk::role_line_metrics
#include "tk/theme.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace tesseract::views
{

// Member rows shown while the list is collapsed.
constexpr std::size_t kCollapsedMemberRows = 5;

// Display order: higher power level first, then display name, case-insensitive.
static bool member_before(const tesseract::RoomMember& a, const tesseract::RoomMember& b)
{
    if (a.power_level != b.power_level)
    {
        return a.power_level > b.power_level;
    }
    return std::lexicographical_compare(a.display_name.begin(), a.display_name.end(),
                                        b.display_name.begin(), b.display_name.end(),
                                        [](unsigned char x, unsigned char y)
                                        {
                                            return std::tolower(x) < std::tolower(y);
                                        });
}

// ─────────────────────────────────────────────────────────────────────────
//  RoomInfoPanelBody
// ─────────────────────────────────────────────────────────────────────────

RoomInfoPanelBody::RoomInfoPanelBody()
{
    // Keyboard stand-ins first, so they never precede a real control in
    // reverse-order pointer dispatch (they're pointer-transparent anyway).
    badge_flow_ = add_child(tk::create_widget<tk::BadgeFlow>(this));
    avatar_area_ =
        add_child(tk::create_widget<tk::HoverArea>(this, tk::HoverStyle::Ring, kAvatarD * 0.5f));
    avatar_area_->set_on_click(
        [this]
        {
            if (on_avatar_clicked && !avatar_url_.empty())
            {
                on_avatar_clicked(avatar_url_, display_name_);
            }
        });
    avatar_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
    avatar_target_->set_accessible_name(tk::tr("View room avatar"));
    avatar_target_->set_focus_ring_radius(kAvatarD * 0.5f);
    avatar_target_->on_activate = [this]
    {
        if (on_avatar_clicked && !avatar_url_.empty())
        {
            on_avatar_clicked(avatar_url_, display_name_);
        }
    };
    topic_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
    topic_target_->set_role(tk::Role::Group);
    topic_target_->set_accessible_name(tk::tr("Topic links"));
    topic_target_->on_link_activated = [this](const std::string& url)
    {
        if (on_link_clicked)
        {
            on_link_clicked(url);
        }
    };
    media_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
    media_target_->set_accessible_name(tk::tr("Media"));
    media_target_->on_activate = [this]
    {
        if (on_media_view_requested)
        {
            on_media_view_requested(room_id_);
        }
    };
    knock_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
    knock_target_->set_accessible_name(tk::tr("Requests to join"));
    knock_target_->on_activate = [this]
    {
        if (on_knock_requests_view_requested)
        {
            on_knock_requests_view_requested(room_id_);
        }
    };
    members_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
    members_target_->on_activate = [this]
    {
        const auto* mem = member_at_(static_cast<std::size_t>(member_cursor_));
        if (mem && on_member_clicked)
        {
            on_member_clicked(mem->user_id, mem->display_name, mem->avatar_url);
        }
    };
    // The context-menu key's right-click at the target (the cursor row)
    // reaches on_right_click() — the member menu — with no extra wiring.
    members_target_->on_key = [this](const tk::KeyEvent& e)
    {
        return move_member_cursor_(e);
    };

    if (host())
    {
        auto field = tk::create_widget<tk::TextArea>(this, kTopicEditH);
        field->set_visible(false);
        field->set_on_changed(
            [this](const std::string& t)
            {
                topic_edit_text_ = t;
            });
        topic_field_ = add_child(std::move(field));
    }

    member_menu_ = add_child(std::make_unique<PopupMenu>());
    member_menu_->on_dismissed = [this]
    {
        member_menu_->close();
    };
    member_menu_->on_layout_changed = [this]
    {
        if (auto* h = host())
        {
            h->request_relayout();
            h->request_repaint();
        }
    };

    edit_topic_btn_ = add_child(tk::create_widget<tk::Button>(
        this, "\xE2\x9C\x8E", std::function<void()>{}, tk::Button::Variant::Icon));
    edit_topic_btn_->set_icon(kEditSvg, 16.0f);
    edit_topic_btn_->set_accessible_name(tk::tr("Edit topic"));
    save_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Save"), std::function<void()>{}, tk::Button::Variant::Primary));
    cancel_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Cancel"), std::function<void()>{}, tk::Button::Variant::Subtle));
    expand_btn_ = add_child(tk::create_widget<tk::Button>(this, tk::tr("Show all \xE2\x96\xBE"),
                                                          std::function<void()>{},
                                                          tk::Button::Variant::Subtle));
    invite_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Invite people"), std::function<void()>{}, tk::Button::Variant::Subtle));
    export_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Export History"), std::function<void()>{}, tk::Button::Variant::Subtle));
    leave_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Leave Room"), std::function<void()>{}, tk::Button::Variant::Subtle));
    invite_btn_->set_leading_icon(kUserRoundPlusSvg, 16.0f);
    export_btn_->set_leading_icon(kDownloadSvg, 16.0f);
    export_btn_->set_visible(false);
    leave_btn_->set_leading_icon(kLeaveRoomSvg, 16.0f);

    // Favourite / Low-priority tag switches (mutually exclusive in the UI).
    favourite_btn_ = add_child(tk::create_widget<tk::SwitchButton>(this, tk::tr("Favourite")));
    favourite_btn_->on_change = [this](bool on)
    {
        if (on && low_priority_btn_)
        {
            low_priority_btn_->set_checked(false);
        }
        if (on_favourite_changed)
        {
            on_favourite_changed(room_id_, on);
        }
        if (on_layout_changed)
        {
            on_layout_changed(); // repaint both switches
        }
    };

    low_priority_btn_ =
        add_child(tk::create_widget<tk::SwitchButton>(this, tk::tr("Low priority")));
    low_priority_btn_->on_change = [this](bool on)
    {
        if (on && favourite_btn_)
        {
            favourite_btn_->set_checked(false);
        }
        if (on_low_priority_changed)
        {
            on_low_priority_changed(room_id_, on);
        }
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };

    // ComboBox is added last so it is dispatched first in reverse child order,
    // ensuring its expanded dropdown captures pointer events before leave_btn_.
    auto notif_combo = tk::create_widget<tk::ComboBox>(this);
    notif_combo->set_options({
        {.label = tk::tr("Default"), .value = "default"},
        {.label = tk::tr("All messages"), .value = "all"},
        {.label = tk::tr("Mentions"), .value = "mentions"},
        {.label = tk::tr("Off"), .value = "off"},
    });
    notif_combo->set_selected_value("default");
    notif_combo->on_changed = [this](std::string value)
    {
        if (on_notification_mode_changed)
        {
            on_notification_mode_changed(room_id_, std::move(value));
        }
    };
    notification_combo_ = add_child(std::move(notif_combo));

    edit_topic_btn_->set_on_click(
        [this]()
        {
            editing_topic_ = true;
            topic_edit_text_ = topic_;
            if (topic_field_)
            {
                topic_field_->set_text(topic_edit_text_);
            }
            if (on_layout_changed)
            {
                on_layout_changed();
            }
        });
    save_btn_->set_on_click(
        [this]()
        {
            // Optimistically reflect the new topic immediately; refresh_info()
            // will reconcile when the SDK echoes the state event back.
            // An unchanged topic is not a save: sending it could only fail and
            // "restore" something else.
            if (topic_ != topic_edit_text_)
            {
                topic_before_save_ = topic_; // put back if the save fails
                topic_ = topic_edit_text_;
                topic_html_ = {};
                topic_spans_ = autolink_plain_to_spans(topic_);
                topic_layout_.reset();
                if (on_save_topic)
                {
                    on_save_topic(room_id_, topic_edit_text_);
                }
            }
            editing_topic_ = false;
            if (on_layout_changed)
            {
                on_layout_changed();
            }
        });
    cancel_btn_->set_on_click(
        [this]()
        {
            editing_topic_ = false;
            topic_edit_text_ = topic_;
            if (on_layout_changed)
            {
                on_layout_changed();
            }
        });
    expand_btn_->set_on_click(
        [this]()
        {
            expand_members_();
        });
    leave_btn_->set_on_click(
        [this]()
        {
            if (on_leave_room)
            {
                on_leave_room(room_id_);
            }
        });
    export_btn_->set_on_click(
        [this]()
        {
            if (on_export_history_requested)
            {
                on_export_history_requested(room_id_);
            }
        });
    invite_btn_->set_on_click(
        [this]()
        {
            if (on_invite_requested)
            {
                on_invite_requested(room_id_);
            }
        });
    // Hidden until the shell confirms the user may invite — see
    // set_invite_visible().
    invite_btn_->set_visible(false);

    // save, cancel, and expand are hidden until needed
    save_btn_->set_visible(false);
    cancel_btn_->set_visible(false);
    expand_btn_->set_visible(false);
}

void RoomInfoPanelBody::topic_save_failed(const std::string& attempted)
{
    // Only undo the optimistic value: a topic the server has since sent, or
    // one the user has typed again, is not this save's to revert.
    if (topic_ != attempted)
    {
        return;
    }
    topic_ = topic_before_save_;
    topic_html_ = {};
    topic_spans_ = autolink_plain_to_spans(topic_);
    topic_layout_.reset();
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanelBody::set_export_available(bool available)
{
    export_btn_->set_visible(available);
}

bool RoomInfoPanelBody::export_available() const
{
    return export_btn_->own_visible();
}

void RoomInfoPanel::topic_save_failed(const std::string& attempted)
{
    if (body_)
    {
        body_->topic_save_failed(attempted);
    }
}

void RoomInfoPanelBody::open(const tesseract::RoomInfo& info)
{
    member_cursor_ = 0; // a different room's member list
    room_id_ = info.id;
    display_name_ = info.name;
    avatar_url_ = info.effective_avatar_url();
    topic_ = info.topic;
    topic_html_ = info.topic_html;
    is_encrypted_ = info.is_encrypted;
    history_visibility_ = info.history_visibility;
    language_ = info.language;
    is_bridged_ = info.is_bridged && !info.bridge_overridden;
    bridge_network_name_ = info.bridge_network_name;
    bridge_network_avatar_url_ = info.bridge_network_avatar_url;

    open_ = true;
    editing_topic_ = false;
    topic_edit_text_ = {};
    members_expanded_ = false;
    scroll_y_ = 0.0f;

    members_.clear();
    service_members_.clear();
    regular_rows_ = 0;
    service_hdr_y_ = -1.0f;
    members_ordered_ = 0;
    member_layouts_.clear();
    member_rects_.clear();

    name_layout_.reset();
    update_badges_();
    topic_layout_.reset();
    topic_spans_ =
        topic_html_.empty() ? autolink_plain_to_spans(topic_) : std::vector<tk::TextSpan>{};

    expand_btn_->set_label(tk::tr("Show all \xE2\x96\xBE"));

    if (notification_combo_)
    {
        notification_combo_->collapse();
        notification_combo_->set_selected_value("default");
    }
    if (favourite_btn_)
    {
        favourite_btn_->set_checked(info.is_favorite);
    }
    if (low_priority_btn_)
    {
        low_priority_btn_->set_checked(info.is_low_priority);
    }
    if (on_fetch_notification_mode)
    {
        on_fetch_notification_mode(room_id_);
    }

    if (on_fetch_members)
    {
        on_fetch_members(room_id_);
    }
}

void RoomInfoPanelBody::refresh_info(const tesseract::RoomInfo& info)
{
    if (!open_)
    {
        return;
    }
    display_name_ = info.name;
    avatar_url_ = info.effective_avatar_url();
    is_encrypted_ = info.is_encrypted;
    history_visibility_ = info.history_visibility;
    language_ = info.language;
    is_bridged_ = info.is_bridged && !info.bridge_overridden;
    bridge_network_name_ = info.bridge_network_name;
    bridge_network_avatar_url_ = info.bridge_network_avatar_url;
    // Authoritative re-sync after a server-side tag change.
    if (favourite_btn_)
    {
        favourite_btn_->set_checked(info.is_favorite);
    }
    if (low_priority_btn_)
    {
        low_priority_btn_->set_checked(info.is_low_priority);
    }
    if (topic_ != info.topic || topic_html_ != info.topic_html)
    {
        topic_ = info.topic;
        topic_html_ = info.topic_html;
        topic_layout_.reset();
        topic_spans_ =
            topic_html_.empty() ? autolink_plain_to_spans(topic_) : std::vector<tk::TextSpan>{};
    }
    name_layout_.reset();
    update_badges_();
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

// The badge names the room's visibility with the same labels as the security
// page's option list, behind a prefix so the eye glyph has a subject. An
// unknown wire value is shown as it arrived.
static std::string history_visibility_label(const std::string& value)
{
    if (value == "world_readable")
    {
        return tk::trf(tk::tr("History: {0}"), {tk::tr("Anyone")});
    }
    if (value == "shared")
    {
        return tk::trf(tk::tr("History: {0}"), {tk::tr("Members")});
    }
    if (value == "invited")
    {
        return tk::trf(tk::tr("History: {0}"), {tk::tr("Members (since invited)")});
    }
    if (value == "joined")
    {
        return tk::trf(tk::tr("History: {0}"), {tk::tr("Members (since joined)")});
    }
    return value;
}

void RoomInfoPanelBody::update_badges_()
{
    std::vector<tk::BadgeFlow::Badge> badges;
    if (is_encrypted_)
    {
        badges.push_back({tk::tr("Encrypted"), kLockKeyholeSvg, {}});
    }
    if (!history_visibility_.empty())
    {
        badges.push_back({history_visibility_label(history_visibility_), kEyeSvg, {}});
    }
    if (!language_.empty())
    {
        badges.push_back({bcp47_display_name(language_), kLanguagesSvg, {}});
    }
    if (is_bridged_)
    {
        // Prefer the bridged network's own logo (e.g. WhatsApp's) over the
        // generic cable glyph once it has resolved.
        badges.push_back({bridge_network_name_.empty() ? tk::tr("Bridged") : bridge_network_name_,
                          kCableSvg, [this, url = bridge_network_avatar_url_]() -> const tk::Image*
                          {
                              return (image_provider_ && !url.empty()) ? image_provider_(url)
                                                                       : nullptr;
                          }});
    }
    badge_flow_->set_badges(std::move(badges));
}

void RoomInfoPanelBody::close()
{
    open_ = false;
    // The outer panel becomes invisible on close, which skips this widget in
    // the parent's arrange() traversal — arrange() won't run again to hide
    // topic_field_ itself, so hide it directly here in case of a mid-edit close.
    editing_topic_ = false;
    if (topic_field_)
    {
        topic_field_->set_visible(false);
    }
    if (member_menu_)
    {
        member_menu_->close();
    }
}

void RoomInfoPanelBody::set_avatar_provider(ImageProvider p)
{
    image_provider_ = std::move(p);
}

void RoomInfoPanelBody::set_member_actions_provider(MemberActionsProvider p)
{
    member_actions_provider_ = std::move(p);
}

const std::vector<PopupMenu::Item>& RoomInfoPanelBody::member_menu_items_for_test() const
{
    static const std::vector<PopupMenu::Item> kEmpty;
    return member_menu_ ? member_menu_->items_for_test() : kEmpty;
}

std::string RoomInfoPanelBody::badge_labels_for_test() const
{
    return badge_flow_ ? badge_flow_->access_name() : std::string();
}

// Puts the first `count` members in display order. A roster can run to
// tens of thousands, and a collapsed list shows five rows, so the rest stays
// unordered until the list expands.
void RoomInfoPanelBody::order_members_(std::size_t count)
{
    count = std::min(count, members_.size());
    if (count <= members_ordered_)
    {
        return;
    }
    std::partial_sort(members_.begin(), members_.begin() + static_cast<std::ptrdiff_t>(count),
                      members_.end(), member_before);
    members_ordered_ = count;
}

void RoomInfoPanelBody::expand_members_()
{
    order_members_(members_.size());
    members_expanded_ = true;
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

std::vector<std::string> RoomInfoPanelBody::shown_member_names_for_test() const
{
    std::vector<std::string> names;
    const std::size_t rows = shown_member_count_();
    names.reserve(rows);
    for (std::size_t i = 0; i < rows; ++i)
    {
        names.push_back(member_at_(i)->display_name);
    }
    return names;
}

tk::Rect RoomInfoPanelBody::member_row_rect_for_test(int i) const
{
    if (i < 0 || std::cmp_greater_equal(i, member_rects_.size()))
    {
        return {};
    }
    tk::Rect r = member_rects_[static_cast<std::size_t>(i)];
    r.y -= scroll_y_;
    return r;
}

void RoomInfoPanelBody::set_presence_provider(PresenceProvider p)
{
    presence_provider_ = std::move(p);
}

void RoomInfoPanelBody::set_default_power_level(std::int64_t level)
{
    if (level == users_default_)
    {
        return;
    }
    users_default_ = level;
    member_layouts_.clear(); // role labels (and name widths) change
    if (auto* h = host())
    {
        h->request_repaint();
    }
}

std::string RoomInfoPanelBody::member_access_name_(const tesseract::RoomMember& mem) const
{
    const std::string& name = mem.display_name.empty() ? mem.user_id : mem.display_name;
    const std::string role =
        member_role_label(member_role(mem.power_level, users_default_), mem.power_level);
    // TRANSLATORS: a member list row read by screen readers: {0} = the
    // member's name, {1} = their role (Admin, Moderator, ...).
    return role.empty() ? name : tk::trf(tk::tr("{0}, {1}"), {name, role});
}

std::string RoomInfoPanelBody::member_role_label_for_test(int row) const
{
    const auto* mem = row >= 0 ? member_at_(static_cast<std::size_t>(row)) : nullptr;
    return mem ? member_role_label(member_role(mem->power_level, users_default_), mem->power_level)
               : std::string{};
}

std::string RoomInfoPanelBody::member_access_name_for_test(int row) const
{
    const auto* mem = row >= 0 ? member_at_(static_cast<std::size_t>(row)) : nullptr;
    return mem ? member_access_name_(*mem) : std::string{};
}

const tesseract::RoomMember* RoomInfoPanelBody::member_at_(std::size_t row) const
{
    if (row < regular_rows_)
    {
        return row < members_.size() ? &members_[row] : nullptr;
    }
    const std::size_t i = row - regular_rows_;
    return i < service_members_.size() ? &service_members_[i] : nullptr;
}

std::size_t RoomInfoPanelBody::shown_member_count_() const
{
    const std::size_t regular = std::min(regular_rows_, members_.size());
    return std::min(member_rects_.size(), regular + service_members_.size());
}

void RoomInfoPanelBody::set_members(std::vector<tesseract::RoomMember> members)
{
    // Service members are listed apart from the regular roster, never mixed in.
    const auto service_begin = std::stable_partition(members.begin(), members.end(),
                                                     [](const auto& m)
                                                     {
                                                         return !m.is_service_member;
                                                     });
    service_members_.assign(std::make_move_iterator(service_begin),
                            std::make_move_iterator(members.end()));
    members.erase(service_begin, members.end());
    std::sort(service_members_.begin(), service_members_.end(), member_before);
    regular_rows_ = 0;
    service_hdr_y_ = -1.0f;

    members_ = std::move(members);
    members_ordered_ = 0;
    // An already-expanded list shows every row, so every row needs ordering.
    order_members_(members_expanded_ ? members_.size() : kCollapsedMemberRows);
    member_layouts_.clear();
    member_rects_.clear();

    const int total = static_cast<int>(members_.size());
    expand_btn_->set_label(tk::trf(tk::tr("Show all ({0}) \xE2\x96\xBE"), {std::to_string(total)}));

    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanelBody::set_notification_mode(std::string mode)
{
    if (!open_)
    {
        return;
    }
    if (notification_combo_)
    {
        notification_combo_->set_selected_value(mode);
    }
}

void RoomInfoPanelBody::set_media_count(int count)
{
    if (count == media_count_)
    {
        return;
    }
    media_count_ = count;
    media_row_layout_.reset();
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanelBody::set_knock_requests_visible(bool visible)
{
    if (visible == knock_row_visible_)
    {
        return;
    }
    knock_row_visible_ = visible;
    knock_row_layout_.reset();
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanelBody::set_invite_visible(bool visible)
{
    if (!invite_btn_ || visible == invite_btn_->own_visible())
    {
        return;
    }
    invite_btn_->set_visible(visible);
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanelBody::on_theme_changed(const tk::Theme& t)
{
    if (t.high_contrast != high_contrast_)
    {
        high_contrast_ = t.high_contrast;
        topic_layout_.reset();
    }
    // topic_field_ sits directly on this widget's own fill, no separate
    // inset fill behind topic_rect_ — see Widget::background_color()'s doc
    // comment. Must be set here (topic_field_'s direct parent) rather than
    // on the outer RoomInfoPanel for TextArea's ancestor lookup to find it.
    set_background_color(t.palette.chrome_bg);
    if (topic_field_)
    {
        topic_field_->set_text_color(t.palette.text_primary);
    }
    if (edit_topic_btn_)
    {
        edit_topic_btn_->set_icon_color_override(t.palette.text_secondary);
    }
}

// ── layout ────────────────────────────────────────────────────────────────

float RoomInfoPanelBody::measure_topic_height_(tk::CanvasFactory& factory, float max_w)
{
    topic_truncated_ = false;

    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    st.halign = tk::TextHAlign::Leading;
    st.wrap = true;
    st.max_width = max_w;

    if (!topic_layout_)
    {
        if (!topic_html_.empty())
        {
            auto spans = topic_html_to_spans(topic_html_);
            if (high_contrast_)
            {
                flatten_span_colours(spans);
            }
            topic_layout_ = factory.build_rich_text(spans, st);
        }
        else if (!topic_spans_.empty())
        {
            topic_layout_ = factory.build_rich_text(topic_spans_, st);
        }
        else if (!topic_.empty())
        {
            topic_layout_ = factory.build_text(topic_, st);
        }
    }

    // Empty topic → a single "No topic set." placeholder line.
    const tk::TextLayout* lo = topic_layout_.get();
    std::unique_ptr<tk::TextLayout> placeholder;
    if (!lo)
    {
        placeholder = factory.build_text(tk::tr("No topic set."), st);
        lo = placeholder.get();
    }
    if (!lo)
    {
        return 20.0f; // defensive fallback (~1 Body line)
    }

    const int lines = std::max(1, lo->line_count());
    const float line_h = lo->measure().h / static_cast<float>(lines);
    const int shown = std::min(lines, kTopicMaxLines);
    topic_truncated_ = lines > kTopicMaxLines;
    return line_h * static_cast<float>(shown);
}

tk::Size RoomInfoPanelBody::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void RoomInfoPanelBody::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    bounds_ = bounds;
    clamp_scroll(); // clamps scroll_y_ against content_height_ from the previous pass

    const float px = bounds_.x;
    const float iw = kPanelW - kPadX * 2.0f;
    const float origin_y = bounds_.y - scroll_y_;

    // y is a CONTENT-LOCAL cursor (0 == top of unscrolled content). Direct-
    // painted rects are stored content-local (converted to world only at
    // paint/hit-test time); widget children need real WORLD rects for their
    // own arrange(), so `origin_y + y` bakes the current scroll in — a full
    // relayout runs on every scroll change (wheel or scrollbar drag, see
    // on_wheel/on_pointer_drag), so this is never stale.
    float y = 0.0f;

    // Avatar circle (72×72), centred in panel
    avatar_rect_ = {(kPanelW - kAvatarD) * 0.5f, y, kAvatarD, kAvatarD};
    y += kAvatarD + kPadY;

    // Room name row height estimate: Title = ~20px
    constexpr float kNameH = 20.0f;
    y += kNameH + 4.0f;

    // Badge row: wraps onto extra lines when the badges don't fit one.
    badge_block_h_ = std::max(16.0f, badge_flow_->measure(lc, {iw, 0.0f}).h);
    badge_flow_->arrange(lc, {px + kPadX, origin_y + y, iw, badge_block_h_});
    y += badge_block_h_ + 4.0f;

    // Separator + "Topic" section header (Small ~12px)
    y += 1.0f + kPadY + 12.0f + 4.0f;

    // Topic text region — fixed 80px tall (NativeTextArea height when editing)
    // Topic height adapts to the wrapped line count (capped at kTopicMaxLines);
    // when editing, a fixed editable area is used instead.
    const float topic_h = editing_topic_ ? kTopicEditH : measure_topic_height_(lc.factory, iw);
    if (editing_topic_)
    {
        topic_truncated_ = false;
    }
    topic_rect_ = {kPadX, y, iw, topic_h};
    y += topic_h + 4.0f;

    if (topic_field_)
    {
        topic_field_->set_visible(editing_topic_);
        if (editing_topic_)
        {
            topic_field_->arrange(
                lc, {px + topic_rect_.x, origin_y + topic_rect_.y, topic_rect_.w, topic_rect_.h});
        }
    }

    // Edit topic button: 28×28 to the right of the topic header
    if (edit_topic_btn_)
    {
        const float ebx = px + kPanelW - kPadX - kSmallEditH;
        const float eby = topic_rect_.y - 12.0f - kSmallEditH;
        edit_topic_btn_->arrange(lc, {ebx, origin_y + eby, kSmallEditH, kSmallEditH});
        edit_topic_btn_->set_visible(!editing_topic_);
    }

    // Save + Cancel buttons (visible only when editing)
    const bool show_edit_btns = editing_topic_;
    if (save_btn_)
    {
        save_btn_->set_visible(show_edit_btns);
        if (show_edit_btns)
        {
            save_btn_->arrange(lc, {px + kPadX, origin_y + y, iw * 0.5f - 4.0f, kSmallEditH});
        }
    }
    if (cancel_btn_)
    {
        cancel_btn_->set_visible(show_edit_btns);
        if (show_edit_btns)
        {
            cancel_btn_->arrange(
                lc, {px + kPadX + iw * 0.5f + 4.0f, origin_y + y, iw * 0.5f - 4.0f, kSmallEditH});
        }
    }
    if (show_edit_btns)
    {
        y += kSmallEditH + kPadY;
    }

    // Separator + Favourite / Low-priority switch rows — between topic & members.
    tags_sep_y_ = y;
    y += 1.0f + kPadY;
    tags_row_y_ = y;
    if (favourite_btn_)
    {
        favourite_btn_->arrange(lc, {px + kPadX, origin_y + y, iw, kButtonH});
    }
    if (low_priority_btn_)
    {
        low_priority_btn_->arrange(lc, {px + kPadX, origin_y + y + kButtonH, iw, kButtonH});
    }
    y += 2.0f * kButtonH + kPadY;

    // Separator + "Members (N)" section header
    y += 1.0f + kPadY + 12.0f + 4.0f;

    // Member rows
    const int total_members = static_cast<int>(members_.size());
    const int visible_members =
        (members_expanded_ || std::cmp_less_equal(total_members, kCollapsedMemberRows))
            ? total_members
            : static_cast<int>(kCollapsedMemberRows);

    member_rects_.clear();
    for (int i = 0; i < visible_members; ++i)
    {
        member_rects_.push_back({0.0f, y, kPanelW, kMemberRowH});
        y += kMemberRowH;
    }
    regular_rows_ = static_cast<std::size_t>(visible_members);

    // Expand button (shown when >5 members and not expanded)
    const bool show_expand =
        !members_expanded_ && std::cmp_greater(total_members, kCollapsedMemberRows);
    if (expand_btn_)
    {
        expand_btn_->set_visible(show_expand);
        if (show_expand)
        {
            expand_btn_->arrange(lc, {px + kPadX, origin_y + y, iw, kButtonH});
            y += kButtonH + kPadY;
        }
    }

    // "Service members (N)" section below the regular members (MSC4171).
    service_hdr_y_ = -1.0f;
    if (!service_members_.empty())
    {
        service_hdr_y_ = y + 4.0f;
        y += 4.0f + 12.0f + 4.0f;
        for (std::size_t i = 0; i < service_members_.size(); ++i)
        {
            member_rects_.push_back({0.0f, y, kPanelW, kMemberRowH});
            y += kMemberRowH;
        }
    }

    // Notifications section — before Leave Room
    {
        notif_sep_y_ = y;
        y += 1.0f + kPadY;
        y += 12.0f + 6.0f; // section header
        if (notification_combo_)
        {
            notification_combo_->arrange(lc, {px + kPadX, origin_y + y, iw, 32.0f});
            y += 32.0f + kPadY;
        }
    }

    // "Media (N)" row — direct-painted/hit-tested like the member rows
    // (see on_pointer_down/up/move). No popup of its own, so it doesn't
    // participate in the leave/combo paint-order inversion below.
    media_row_rect_ = {0.0f, y, kPanelW, kMediaRowH};
    y += kMediaRowH + kPadY;

    // "Requests to join (N)" row (MSC2403) — same direct-painted/hit-tested
    // treatment, only present when the shell has determined the room is
    // knock/knock_restricted and the current user can moderate it.
    knock_row_rect_ = {};
    if (knock_row_visible_)
    {
        knock_row_rect_ = {0.0f, y, kPanelW, kMediaRowH};
        y += kMediaRowH + kPadY;
    }

    // Invite button: first of the action buttons, only when the user may
    // invite (see set_invite_visible()).
    if (invite_btn_ && invite_btn_->own_visible())
    {
        const float invite_y = y + kPadY;
        invite_btn_->arrange(lc, {px + kPadX, origin_y + invite_y, iw, kButtonH});
        y = invite_y + kButtonH;
    }

    // Export History button: flows after content, above the leave button
    // (export is non-destructive; leave is not — the more dangerous action
    // sits lower/last).
    if (export_btn_ && export_btn_->own_visible())
    {
        const float export_y = y + kPadY;
        export_btn_->arrange(lc, {px + kPadX, origin_y + export_y, iw, kButtonH});
        y = export_y + kButtonH;
    }

    // Leave button: flows after content, never overlaps the member list.
    if (leave_btn_)
    {
        const float leave_y = y + kPadY;
        leave_btn_->arrange(lc, {px + kPadX, origin_y + leave_y, iw, kButtonH});
        y = leave_y + kButtonH + kPadY;
    }

    // content_height_: natural, unscrolled height of the whole content column.
    content_height_ = y;

    place_keyboard_targets_(lc);
}

bool RoomInfoPanelBody::move_member_cursor_(const tk::KeyEvent& e)
{
    if (e.ctrl || e.alt || e.meta)
    {
        return false;
    }
    const int rows = static_cast<int>(shown_member_count_());
    if (rows == 0)
    {
        return false;
    }
    int next = member_cursor_;
    switch (e.key)
    {
    case tk::Key::Up:
        next = std::max(0, member_cursor_ - 1);
        break;
    case tk::Key::Down:
        next = std::min(rows - 1, member_cursor_ + 1);
        break;
    case tk::Key::Home:
        next = 0;
        break;
    case tk::Key::End:
        next = rows - 1;
        break;
    default:
        return false;
    }
    member_cursor_ = next;
    // Move the target (and its ring) onto the new row right away, then keep
    // that row on screen; scroll_into_view's relayout re-places it after.
    const tk::Rect r = member_rects_[static_cast<std::size_t>(next)];
    const tk::Rect w{bounds_.x + r.x + 4.0f, bounds_.y - scroll_y_ + r.y + 1.0f, r.w - 8.0f,
                     r.h - 2.0f};
    members_target_->set_target_rect(w);
    scroll_into_view(w);
    const auto& mem = *member_at_(static_cast<std::size_t>(next));
    members_target_->set_accessible_name(member_access_name_(mem));
    if (auto* h = host())
    {
        h->show_tooltip(members_target_, mem.display_name.empty() ? mem.user_id : mem.display_name,
                        w);
        h->request_repaint();
    }
    if (member_menu_)
    {
        member_menu_->close(); // anchored to the previous row
    }
    return true;
}

void RoomInfoPanelBody::place_keyboard_targets_(tk::LayoutCtx& lc)
{
    const float origin_y = bounds_.y - scroll_y_;
    const auto world = [&](tk::Rect r)
    {
        return tk::Rect{bounds_.x + r.x, origin_y + r.y, r.w, r.h};
    };
    const auto inset = [](tk::Rect r)
    {
        return tk::Rect{r.x + 4.0f, r.y + 1.0f, r.w - 8.0f, r.h - 2.0f};
    };

    const bool can_view_avatar = !avatar_url_.empty() && on_avatar_clicked;
    const tk::Rect avatar_hit = can_view_avatar && open_ ? world(avatar_rect_) : tk::Rect{};
    avatar_target_->arrange(lc, avatar_hit);
    avatar_area_->arrange(lc, avatar_hit);

    if (topic_links_html_ != topic_html_)
    {
        topic_links_html_ = topic_html_;
        topic_html_spans_ =
            topic_html_.empty() ? std::vector<tk::TextSpan>{} : topic_html_to_spans(topic_html_);
    }
    topic_target_->set_links_from_spans(topic_html_.empty() ? topic_spans_ : topic_html_spans_);
    topic_target_->arrange(lc, open_ && !editing_topic_ ? world(topic_rect_) : tk::Rect{});

    media_target_->arrange(lc, open_ ? inset(world(media_row_rect_)) : tk::Rect{});
    knock_target_->arrange(lc, open_ && knock_row_visible_ ? inset(world(knock_row_rect_))
                                                           : tk::Rect{});

    const int rows = static_cast<int>(shown_member_count_());
    member_cursor_ = rows > 0 ? std::clamp(member_cursor_, 0, rows - 1) : 0;
    if (rows > 0 && open_)
    {
        const auto& mem = *member_at_(static_cast<std::size_t>(member_cursor_));
        members_target_->set_accessible_name(member_access_name_(mem));
        members_target_->set_accessible_description(
            tk::trf(tk::tr("Member {0} of {1}"),
                    {std::to_string(member_cursor_ + 1), std::to_string(rows)}));
        members_target_->arrange(
            lc, inset(world(member_rects_[static_cast<std::size_t>(member_cursor_)])));
    }
    else
    {
        members_target_->arrange(lc, {});
    }
}

// ── paint ─────────────────────────────────────────────────────────────────

// Genuine override, kept intentionally (see the paint_children()-automation
// work in ui/shared/tk/widget.h): badges, topic text/edit-toggle, member
// rows, and separators are all hand-drawn procedurally and interleaved with
// conditional child-button painting (edit_topic_btn_ only when
// !editing_topic_, etc.) throughout a single clipped region — this is the
// most complex case in the codebase and doesn't reduce to a fixed
// before/after split by itself, which is why it's paint_before_children()
// (direct-painted content) + the base class's own paint_children() (widget
// children, already positioned in world space by arrange() above) +
// paint_after_children() (pop the clip, paint the scrollbar thumb).
void RoomInfoPanelBody::paint_before_children(tk::PaintCtx& ctx)
{
    if (!open_)
    {
        return;
    }

    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;

    cv.fill_rect(bounds_, pal.chrome_bg);
    cv.push_clip_rect(bounds_);

    const float origin_y = bounds_.y - scroll_y_;
    const auto to_world = [&](tk::Rect r)
    {
        return tk::Rect{bounds_.x + r.x, origin_y + r.y, r.w, r.h};
    };

    // Avatar
    const tk::Rect avatar_w = to_world(avatar_rect_);
    const tk::Point av_centre{avatar_w.x + kAvatarD * 0.5f, avatar_w.y + kAvatarD * 0.5f};
    const tk::Image* av_img = nullptr;
    if (image_provider_ && !avatar_url_.empty())
    {
        av_img = image_provider_(avatar_url_);
    }
    {
        std::string_view disp =
            display_name_.empty() ? std::string_view("?") : std::string_view(display_name_);
        draw_avatar(cv, av_img, av_centre, kAvatarD, disp, pal.accent,
                    tk::accent_foreground(ctx.theme));
    }

    // Room name (Title, centred, ellipsis)
    const float text_max_w = kPanelW - kPadX * 2.0f;
    const float name_y = avatar_w.y + kAvatarD + kPadY;

    if (!name_layout_)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Title;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = text_max_w;
        name_layout_ = ctx.factory.build_text(display_name_.empty() ? room_id_ : display_name_, st);
    }
    if (name_layout_)
    {
        const tk::Size sz = name_layout_->measure();
        const float tx = bounds_.x + (kPanelW - sz.w) * 0.5f;
        cv.draw_text(*name_layout_, {tx, name_y}, pal.text_primary);
    }

    // Badge row (tk::BadgeFlow wraps; its height was fixed in arrange()).
    const float badge_y = name_y + 20.0f + 4.0f;
    if (badge_flow_)
    {
        badge_flow_->paint(ctx);
    }

    // Separator before Topic section
    const float sep1_y = badge_y + badge_block_h_ + kPadY * 0.5f;
    cv.fill_rect({bounds_.x + kPadX, sep1_y, kPanelW - kPadX * 2.0f, 1.0f}, pal.separator);

    // "Topic" section header (Small, muted)
    const float section_topic_y = sep1_y + 1.0f + 4.0f;
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.halign = tk::TextHAlign::Leading;
        st.max_width = text_max_w;
        auto lbl = ctx.factory.build_text(tk::tr("Topic"), st);
        if (lbl)
        {
            cv.draw_text(*lbl, {bounds_.x + kPadX, section_topic_y}, pal.text_muted);
        }
    }

    // Edit topic button (only when not editing)
    if (edit_topic_btn_ && !editing_topic_)
    {
        edit_topic_btn_->paint(ctx);
    }

    const tk::Rect topic_rect_w = to_world(topic_rect_);

    // Topic text (drawn when not editing)
    if (!editing_topic_)
    {
        if (!topic_layout_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.halign = tk::TextHAlign::Leading;
            st.wrap = true;
            st.max_width = text_max_w;

            if (!topic_html_.empty())
            {
                auto spans = topic_html_to_spans(topic_html_);
                if (ctx.theme.high_contrast)
                {
                    flatten_span_colours(spans);
                }
                topic_layout_ = ctx.factory.build_rich_text(spans, st);
            }
            else if (!topic_spans_.empty())
            {
                topic_layout_ = ctx.factory.build_rich_text(topic_spans_, st);
            }
            else if (!topic_.empty())
            {
                topic_layout_ = ctx.factory.build_text(topic_, st);
            }
        }
        // topic_rect_ is sized to the wrapped topic up to kTopicMaxLines lines
        // (see measure_topic_height_); clip to it so a longer topic is cut at
        // the cap (the full text is then available via the hover tooltip).
        tk::ClipScope clip(ctx.canvas, topic_rect_w);
        if (topic_layout_)
        {
            cv.draw_text(*topic_layout_, {topic_rect_w.x, topic_rect_w.y}, pal.text_primary);
        }
        else if (topic_.empty())
        {
            // Placeholder
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.max_width = text_max_w;
            auto lbl = ctx.factory.build_text(tk::tr("No topic set."), st);
            if (lbl)
            {
                cv.draw_text(*lbl, {topic_rect_w.x, topic_rect_w.y}, pal.text_muted);
            }
        }
    }
    else if (topic_field_ && topic_field_->visible())
    {
        topic_field_->paint(ctx);
    }

    // Save + Cancel when editing
    if (save_btn_ && editing_topic_)
    {
        save_btn_->paint(ctx);
    }
    if (cancel_btn_ && editing_topic_)
    {
        cancel_btn_->paint(ctx);
    }

    // Separator + Favourite / Low-priority switch rows (between topic and members).
    cv.fill_rect({bounds_.x + kPadX, origin_y + tags_sep_y_, kPanelW - kPadX * 2.0f, 1.0f},
                 pal.separator);
    if (favourite_btn_)
    {
        favourite_btn_->paint(ctx);
    }
    if (low_priority_btn_)
    {
        low_priority_btn_->paint(ctx);
    }

    // Separator before Members section. Mirror arrange(): topic region,
    // then (when editing) the edit buttons, then the switch separator +
    // the two switch rows.
    float cur_y = topic_rect_.y + topic_rect_.h + 4.0f;
    if (editing_topic_)
    {
        cur_y += kSmallEditH + kPadY;
    }
    cur_y += 1.0f + kPadY + 2.0f * kButtonH + kPadY; // switch separator + rows
    cv.fill_rect({bounds_.x + kPadX, origin_y + cur_y, kPanelW - kPadX * 2.0f, 1.0f},
                 pal.separator);

    const float section_mem_y = cur_y + 1.0f + 4.0f;

    // "Members (N)" section header
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.max_width = text_max_w;
        const std::string mem_hdr =
            tk::trf(tk::tr("Members ({0})"), {std::to_string(static_cast<int>(members_.size()))});
        auto lbl = ctx.factory.build_text(mem_hdr, st);
        if (lbl)
        {
            cv.draw_text(*lbl, {bounds_.x + kPadX, origin_y + section_mem_y}, pal.text_muted);
        }
    }

    // "Service members (N)" section header, above the service rows
    if (service_hdr_y_ >= 0.0f)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.max_width = text_max_w;
        const std::string hdr =
            tk::trf(tk::tr("Service members ({0})"),
                    {std::to_string(static_cast<int>(service_members_.size()))});
        if (auto lbl = ctx.factory.build_text(hdr, st))
        {
            cv.draw_text(*lbl, {bounds_.x + kPadX, origin_y + service_hdr_y_}, pal.text_muted);
        }
    }

    // Member rows
    // Rebuild member layouts lazily as the cache may be empty
    const int visible_count = static_cast<int>(shown_member_count_());
    if (std::cmp_less(member_layouts_.size(), visible_count))
    {
        member_layouts_.resize(static_cast<std::size_t>(visible_count));
    }

    // Only rows inside the viewport (and the repainted region) are drawn, so
    // an expanded list doesn't request every member's avatar at once. The
    // canvas clip is intersected with bounds_ because backends that don't
    // track clip state report a full-coverage sentinel.
    const tk::Rect clip = cv.clip_rect();
    const float visible_top = std::max(bounds_.y, clip.y);
    const float visible_bot = std::min(bounds_.y + bounds_.h, clip.y + clip.h);

    for (int i = 0; i < visible_count; ++i)
    {
        const tk::Rect row = to_world(member_rects_[static_cast<std::size_t>(i)]);
        if (row.y + row.h <= visible_top || row.y >= visible_bot)
        {
            continue;
        }
        const auto& mem = *member_at_(static_cast<std::size_t>(i));

        // Hover highlight
        if (i == hover_member_)
        {
            cv.fill_rect(row, pal.subtle_hover);
            tk::paint_hc_hover_outline(cv, ctx.theme, row);
        }

        // Small avatar (32×32), 6px from left of panel
        const float sm_av_x = row.x + kPadX;
        const float sm_av_y = row.y + (kMemberRowH - kAvatarSmall) * 0.5f;
        const tk::Point sm_centre{sm_av_x + kAvatarSmall * 0.5f, sm_av_y + kAvatarSmall * 0.5f};

        const tk::Image* mem_img = nullptr;
        if (image_provider_ && !mem.avatar_url.empty())
        {
            mem_img = image_provider_(mem.avatar_url);
            if (!mem_img && on_member_avatar_needed)
            {
                on_member_avatar_needed(mem);
            }
        }
        {
            std::string_view disp_sv = mem.display_name.empty()
                                           ? std::string_view("?")
                                           : std::string_view(mem.display_name);
            draw_avatar(cv, mem_img, sm_centre, kAvatarSmall, disp_sv, pal.avatar_initials_bg,
                        pal.avatar_initials_text);
        }

        // Presence dot — bottom-right of member avatar.
        if (presence_provider_)
        {
            const auto ps = presence_provider_(mem.user_id);
            tk::Color dot_color{};
            bool show_dot = true;
            if (ps == tesseract::PresenceState::Online)
            {
                dot_color = pal.presence_online;
            }
            else if (ps == tesseract::PresenceState::Unavailable)
            {
                dot_color = pal.presence_unavailable;
            }
            else
            {
                show_dot = false;
            }
            if (show_dot)
            {
                constexpr float kDotD = 7.0f; // slightly smaller for 32dp avatar
                constexpr float kRing = 1.5f;
                const float outer_d = kDotD + kRing * 2.0f;
                // Centre on avatar's bottom-right edge: half inside, half outside.
                const float dot_cx = sm_centre.x + kAvatarSmall * 0.5f;
                const float dot_cy = sm_centre.y + kAvatarSmall * 0.5f;
                cv.fill_rounded_rect(
                    {dot_cx - outer_d * 0.5f, dot_cy - outer_d * 0.5f, outer_d, outer_d},
                    outer_d * 0.5f, pal.bg);
                cv.fill_rounded_rect({dot_cx - kDotD * 0.5f, dot_cy - kDotD * 0.5f, kDotD, kDotD},
                                     kDotD * 0.5f, dot_color);
            }
        }

        // Text column: display_name + user_id
        const float txt_x = sm_av_x + kAvatarSmall + 8.0f;
        const float txt_max_w = row.x + row.w - kPadX - txt_x;
        const float name_ty = row.y + (kMemberRowH * 0.5f) - 14.0f;
        const float uid_ty = name_ty + 14.0f + 2.0f;

        auto& ml = member_layouts_[static_cast<std::size_t>(i)];
        if (ml.user_id != mem.user_id)
        {
            ml = {};
            ml.user_id = mem.user_id;
        }

        // Role label (non-default power level), right-aligned on the name
        // line; the name is ellipsized first, so the label keeps its width
        // up to half the text column.
        const MemberRole role = member_role(mem.power_level, users_default_);
        if (!ml.role && role != MemberRole::None)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Small;
            st.halign = tk::TextHAlign::Leading;
            st.trim = tk::TextTrim::Ellipsis;
            st.max_width = txt_max_w * 0.5f;
            ml.role = ctx.factory.build_text(member_role_label(role, mem.power_level), st);
        }
        constexpr float kRoleGap = 8.0f;
        const tk::Size role_sz = ml.role ? ml.role->measure() : tk::Size{};
        const float name_max_w = ml.role ? txt_max_w - role_sz.w - kRoleGap : txt_max_w;

        if (!ml.name)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::SenderName;
            st.halign = tk::TextHAlign::Leading;
            st.trim = tk::TextTrim::Ellipsis;
            st.max_width = name_max_w;
            ml.name = ctx.factory.build_text(
                mem.display_name.empty() ? mem.user_id : mem.display_name, st);
        }
        if (!ml.uid)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Small;
            st.halign = tk::TextHAlign::Leading;
            st.trim = tk::TextTrim::Ellipsis;
            st.max_width = txt_max_w;
            ml.uid = ctx.factory.build_text(mem.user_id, st);
        }

        if (ml.name)
        {
            cv.draw_text(*ml.name, {txt_x, name_ty}, pal.text_primary);
        }
        if (ml.role)
        {
            const float name_h = ml.name ? ml.name->measure().h : role_sz.h;
            cv.draw_text(*ml.role,
                         {txt_x + txt_max_w - role_sz.w, name_ty + (name_h - role_sz.h) * 0.5f},
                         member_role_color(role, pal));
        }
        if (ml.uid)
        {
            cv.draw_text(*ml.uid, {txt_x, uid_ty}, pal.text_muted);
        }
    }

    // Expand button
    if (expand_btn_ && expand_btn_->visible())
    {
        expand_btn_->paint(ctx);
    }

    // Notifications separator + section header
    cv.fill_rect({bounds_.x + kPadX, origin_y + notif_sep_y_, kPanelW - kPadX * 2.0f, 1.0f},
                 pal.separator);
    {
        const float hdr_y = origin_y + notif_sep_y_ + 1.0f + kPadY;
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.halign = tk::TextHAlign::Leading;
        st.max_width = kPanelW - kPadX * 2.0f;
        auto lbl = ctx.factory.build_text(tk::tr("Notifications"), st);
        if (lbl)
        {
            cv.draw_text(*lbl, {bounds_.x + kPadX, hdr_y}, pal.text_muted);
        }
    }

    // "Media (N)" row — plain clickable text row, no chrome, matching the
    // member rows rather than a bordered tk::Button (it navigates to the
    // gallery rather than performing an in-place action).
    {
        const tk::Rect media_row_w = to_world(media_row_rect_);
        if (hover_media_)
        {
            cv.fill_rect(media_row_w, pal.subtle_hover);
            tk::paint_hc_hover_outline(cv, ctx.theme, media_row_w);
        }
        if (!media_row_layout_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.halign = tk::TextHAlign::Leading;
            st.max_width = kPanelW - kPadX * 2.0f;
            media_row_layout_ = ctx.factory.build_text(
                tk::trf(tk::tr("Media ({0})"), {std::to_string(media_count_)}), st);
        }
        if (media_row_layout_)
        {
            const float ty = media_row_w.y + (kMediaRowH - media_row_layout_->measure().h) * 0.5f;
            cv.draw_text(*media_row_layout_, {bounds_.x + kPadX, ty}, pal.text_primary);
        }
    }

    // "Requests to join (N)" row (MSC2403) — same treatment as the
    // "Media (N)" row above; absent entirely when knock_row_visible_ is false.
    if (knock_row_visible_)
    {
        const tk::Rect knock_row_w = to_world(knock_row_rect_);
        if (hover_knock_)
        {
            cv.fill_rect(knock_row_w, pal.subtle_hover);
            tk::paint_hc_hover_outline(cv, ctx.theme, knock_row_w);
        }
        if (!knock_row_layout_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.halign = tk::TextHAlign::Leading;
            st.max_width = kPanelW - kPadX * 2.0f;
            knock_row_layout_ = ctx.factory.build_text(tk::tr("Requests to join"), st);
        }
        if (knock_row_layout_)
        {
            const float ty = knock_row_w.y + (kMediaRowH - knock_row_layout_->measure().h) * 0.5f;
            cv.draw_text(*knock_row_layout_, {bounds_.x + kPadX, ty}, pal.text_primary);
        }
    }

    // Export History + Leave buttons (painted before the notification combo
    // so the combo's expanded dropdown overlays them when open)
    if (invite_btn_ && invite_btn_->own_visible())
    {
        invite_btn_->paint(ctx);
    }
    if (export_btn_ && export_btn_->own_visible())
    {
        export_btn_->paint(ctx);
    }
    if (leave_btn_)
    {
        leave_btn_->paint(ctx);
    }

    // Notification combo — painted last so its dropdown overlays leave btn
    if (notification_combo_)
    {
        notification_combo_->paint(ctx);
    }
}

void RoomInfoPanelBody::paint_after_children(tk::PaintCtx& ctx)
{
    if (!open_)
    {
        return;
    }
    ctx.canvas.pop_clip();
    paint_scrollbar(ctx);
}

// ── pointer events ────────────────────────────────────────────────────────

bool RoomInfoPanelBody::on_pointer_down(tk::Point local)
{
    if (!open_)
    {
        return false;
    }

    if (scrollbar_on_pointer_down(local))
    {
        return true;
    }

    // Convert viewport-local `local` into content-space (unscrolled) to
    // compare against the content-local rects computed in arrange().
    const tk::Point c{local.x, local.y + scroll_y_};

    // Hit-test topic links before member rows.
    if (topic_layout_ && rect_contains(topic_rect_, c))
    {
        const tk::Point ll{c.x - topic_rect_.x, c.y - topic_rect_.y};
        std::string url = topic_layout_->link_at(ll);
        if (!url.empty())
        {
            press_link_url_ = std::move(url);
            return true;
        }
    }

    // Hit-test direct-painted member rows first (not child widgets).
    for (int i = 0; std::cmp_less(i, member_rects_.size()); ++i)
    {
        if (rect_contains(member_rects_[static_cast<std::size_t>(i)], c))
        {
            press_member_ = i;
            return true;
        }
    }
    if (rect_contains(media_row_rect_, c))
    {
        press_media_ = true;
        return true;
    }
    if (knock_row_visible_ && rect_contains(knock_row_rect_, c))
    {
        press_knock_ = true;
        return true;
    }
    // Let child dispatch handle button events inside the panel.
    return false;
}

void RoomInfoPanelBody::on_pointer_up(tk::Point local, bool inside_self)
{
    if (scrollbar_on_pointer_up())
    {
        return;
    }

    const tk::Point c{local.x, local.y + scroll_y_};

    if (!press_link_url_.empty())
    {
        std::string url = std::move(press_link_url_);
        press_link_url_.clear();
        if (inside_self && on_link_clicked)
        {
            if (rect_contains(topic_rect_, c) && topic_layout_)
            {
                const tk::Point ll{c.x - topic_rect_.x, c.y - topic_rect_.y};
                if (topic_layout_->link_at(ll) == url)
                {
                    on_link_clicked(url);
                }
            }
        }
        return;
    }

    if (press_member_ >= 0)
    {
        const int idx = press_member_;
        press_member_ = -1;
        if (inside_self && std::cmp_less(idx, shown_member_count_()))
        {
            if (rect_contains(member_rects_[static_cast<std::size_t>(idx)], c))
            {
                const auto& mem = *member_at_(static_cast<std::size_t>(idx));
                if (on_member_clicked)
                {
                    on_member_clicked(mem.user_id, mem.display_name, mem.avatar_url);
                }
            }
        }
    }

    if (press_media_)
    {
        press_media_ = false;
        if (inside_self)
        {
            if (rect_contains(media_row_rect_, c) && on_media_view_requested)
            {
                on_media_view_requested(room_id_);
            }
        }
    }

    if (press_knock_)
    {
        press_knock_ = false;
        if (inside_self)
        {
            if (knock_row_visible_ && rect_contains(knock_row_rect_, c) &&
                on_knock_requests_view_requested)
            {
                on_knock_requests_view_requested(room_id_);
            }
        }
    }
}

void RoomInfoPanelBody::on_pointer_drag(tk::Point local)
{
    if (scrollbar_on_pointer_drag(local))
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    }
}

bool RoomInfoPanelBody::on_pointer_move(tk::Point local)
{
    if (!open_)
    {
        return false;
    }

    const tk::Point c{local.x, local.y + scroll_y_};

    // Topic tooltip: show the full topic when hovering an over-long (clipped)
    // topic. Mirrors RoomHeader's topic tooltip.
    const bool over_topic = !editing_topic_ && topic_truncated_ && rect_contains(topic_rect_, c);
    if (over_topic && !hover_topic_)
    {
        hover_topic_ = true;
        if (host())
        {
            const float origin_y = bounds_.y - scroll_y_;
            const tk::Rect topic_rect_w{bounds_.x + topic_rect_.x, origin_y + topic_rect_.y,
                                        topic_rect_.w, topic_rect_.h};
            host()->show_tooltip(this, topic_, topic_rect_w);
        }
    }
    else if (!over_topic && hover_topic_)
    {
        hover_topic_ = false;
        if (host())
        {
            host()->hide_tooltip(this);
        }
    }

    // Cursor: pointer when hovering a link in the topic.
    std::string new_link_url;
    if (!editing_topic_ && topic_layout_ && rect_contains(topic_rect_, c))
    {
        const tk::Point ll{c.x - topic_rect_.x, c.y - topic_rect_.y};
        new_link_url = topic_layout_->link_at(ll);
    }
    const bool link_changed = (new_link_url != hover_link_url_);
    if (link_changed)
    {
        hover_link_url_ = new_link_url;
        if (on_link_hovered)
        {
            on_link_hovered(hover_link_url_);
        }
    }

    int prev_hover = hover_member_;
    hover_member_ = -1;

    for (int i = 0; std::cmp_less(i, member_rects_.size()); ++i)
    {
        if (rect_contains(member_rects_[static_cast<std::size_t>(i)], c))
        {
            hover_member_ = i;
            break;
        }
    }

    const bool prev_hover_media = hover_media_;
    hover_media_ = rect_contains(media_row_rect_, c);

    const bool prev_hover_knock = hover_knock_;
    hover_knock_ = knock_row_visible_ && rect_contains(knock_row_rect_, c);

    return hover_member_ != prev_hover || link_changed || hover_media_ != prev_hover_media ||
           hover_knock_ != prev_hover_knock;
}

void RoomInfoPanelBody::on_pointer_leave()
{
    hover_member_ = -1;
    press_member_ = -1;
    hover_media_ = false;
    press_media_ = false;
    hover_knock_ = false;
    press_knock_ = false;
    if (hover_topic_ && host())
    {
        host()->hide_tooltip(this);
    }
    hover_topic_ = false;
    if (!hover_link_url_.empty())
    {
        hover_link_url_.clear();
        if (on_link_hovered)
        {
            on_link_hovered({});
        }
    }
}

bool RoomInfoPanelBody::on_right_click(tk::Point local)
{
    if (!open_ || !member_menu_)
    {
        return false;
    }

    // Same viewport-local → content-local conversion as on_pointer_down.
    const tk::Point c{local.x, local.y + scroll_y_};
    int idx = -1;
    for (int i = 0; std::cmp_less(i, shown_member_count_()); ++i)
    {
        if (rect_contains(member_rects_[static_cast<std::size_t>(i)], c))
        {
            idx = i;
            break;
        }
    }
    if (idx < 0)
    {
        return false;
    }

    const auto& mem = *member_at_(static_cast<std::size_t>(idx));
    const std::string room_id = room_id_;
    const std::string user_id = mem.user_id;
    const std::string name = mem.display_name;
    const std::string avatar = mem.avatar_url;
    const MemberActions actions =
        member_actions_provider_ ? member_actions_provider_(user_id) : MemberActions{};

    std::vector<PopupMenu::Item> items;

    PopupMenu::Item profile;
    profile.svg_icon = kUserRoundSvg;
    profile.label = tk::tr("Show profile");
    profile.on_selected = [this, user_id, name, avatar]
    {
        if (on_member_clicked)
        {
            on_member_clicked(user_id, name, avatar);
        }
    };
    items.push_back(std::move(profile));

    PopupMenu::Item sep;
    sep.is_separator = true;
    items.push_back(std::move(sep));

    // ruma's check misses a target with no explicit entry whose users_default
    // is >= ours, so also require the member to sit below us — unless we are
    // a v12 room creator (INT64_MAX), who outranks everyone.
    const bool outranks =
        actions.own_power_level == INT64_MAX || mem.power_level < actions.own_power_level;
    if (actions.can_change_power_level && outranks)
    {
        PopupMenu::Item power;
        power.svg_icon = kShieldCheckSvg;
        power.label = tk::tr("Change power level\xe2\x80\xa6");
        power.on_selected = [this, room_id, user_id, name, avatar, current = mem.power_level,
                             own = actions.own_power_level]
        {
            if (on_change_power_level)
            {
                on_change_power_level(room_id, user_id, name, avatar, current, own);
            }
        };
        items.push_back(std::move(power));
    }

    PopupMenu::Item kick;
    kick.svg_icon = kUserRoundMinusSvg;
    kick.label = tk::tr("Kick user\xe2\x80\xa6");
    kick.destructive = true;
    kick.enabled = actions.can_kick;
    kick.on_selected = [this, room_id, user_id, name]
    {
        if (on_kick_member)
        {
            on_kick_member(room_id, user_id, name);
        }
    };
    items.push_back(std::move(kick));

    PopupMenu::Item ban;
    ban.svg_icon = kBanSvg;
    ban.label = tk::tr("Ban user\xe2\x80\xa6");
    ban.destructive = true;
    ban.enabled = actions.can_ban;
    ban.on_selected = [this, room_id, user_id, name]
    {
        if (on_ban_member)
        {
            on_ban_member(room_id, user_id, name);
        }
    };
    items.push_back(std::move(ban));

    // Zero-width anchor at the click point: the menu opens to the right of the
    // cursor — same as RoomListView::on_right_click.
    const tk::Rect anchor_world{bounds_.x + local.x, bounds_.y + local.y, 0.0f, 0.0f};
    member_menu_->open(std::move(items), anchor_world);
    return true;
}

void RoomInfoPanelBody::on_popup_dismiss()
{
    if (member_menu_)
    {
        member_menu_->close();
    }
}

bool RoomInfoPanelBody::on_wheel(tk::Point /*local*/, float /*dx*/, float dy, bool /*is_touchpad*/)
{
    if (!open_)
    {
        return false;
    }
    // The menu is anchored to where the row was; don't leave it floating.
    if (member_menu_)
    {
        member_menu_->close();
    }
    const float prev = scroll_y_;
    scroll_y_ += dy;
    clamp_scroll();
    if (scroll_y_ != prev && on_layout_changed)
    {
        on_layout_changed();
    }
    return true;
}

// ─────────────────────────────────────────────────────────────────────────
//  RoomInfoPanel
// ─────────────────────────────────────────────────────────────────────────

void RoomInfoPanel::set_export_available(bool available)
{
    body_->set_export_available(available);
}

bool RoomInfoPanel::export_available() const
{
    return body_->export_available();
}

RoomInfoPanel::RoomInfoPanel()
{
    body_ = add_child(tk::create_widget<RoomInfoPanelBody>(this));
    body_->on_layout_changed = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    body_->on_fetch_notification_mode = [this](std::string room_id)
    {
        if (on_fetch_notification_mode)
        {
            on_fetch_notification_mode(std::move(room_id));
        }
    };
    body_->on_notification_mode_changed = [this](std::string room_id, std::string mode)
    {
        if (on_notification_mode_changed)
        {
            on_notification_mode_changed(std::move(room_id), std::move(mode));
        }
    };
    body_->on_favourite_changed = [this](std::string room_id, bool on)
    {
        if (on_favourite_changed)
        {
            on_favourite_changed(std::move(room_id), on);
        }
    };
    body_->on_low_priority_changed = [this](std::string room_id, bool on)
    {
        if (on_low_priority_changed)
        {
            on_low_priority_changed(std::move(room_id), on);
        }
    };
    body_->on_fetch_members = [this](std::string room_id)
    {
        if (on_fetch_members)
        {
            on_fetch_members(std::move(room_id));
        }
    };
    body_->on_save_topic = [this](std::string room_id, std::string t)
    {
        if (on_save_topic)
        {
            on_save_topic(std::move(room_id), std::move(t));
        }
    };
    body_->on_invite_requested = [this](std::string room_id)
    {
        if (on_invite_requested)
        {
            on_invite_requested(std::move(room_id));
        }
    };
    body_->on_export_history_requested = [this](std::string room_id)
    {
        if (on_export_history_requested)
        {
            on_export_history_requested(std::move(room_id));
        }
    };
    body_->on_media_view_requested = [this](std::string room_id)
    {
        if (on_media_view_requested)
        {
            on_media_view_requested(std::move(room_id));
        }
    };
    body_->on_member_clicked =
        [this](std::string user_id, std::string display_name, std::string avatar_url)
    {
        if (on_member_clicked)
        {
            on_member_clicked(std::move(user_id), std::move(display_name), std::move(avatar_url));
        }
    };
    body_->on_member_avatar_needed = [this](const tesseract::RoomMember& m)
    {
        if (on_member_avatar_needed)
        {
            on_member_avatar_needed(m);
        }
    };
    body_->on_avatar_clicked = [this](std::string avatar_url, std::string display_name)
    {
        if (on_avatar_clicked)
        {
            on_avatar_clicked(std::move(avatar_url), std::move(display_name));
        }
    };
    body_->on_link_clicked = [this](std::string url)
    {
        if (on_link_clicked)
        {
            on_link_clicked(std::move(url));
        }
    };
    body_->on_link_hovered = [this](std::string url)
    {
        if (on_link_hovered)
        {
            on_link_hovered(std::move(url));
        }
    };
    body_->on_knock_requests_view_requested = [this](std::string room_id)
    {
        if (on_knock_requests_view_requested)
        {
            on_knock_requests_view_requested(std::move(room_id));
        }
    };
    body_->on_leave_room = [this](std::string room_id)
    {
        if (on_leave_room)
        {
            on_leave_room(std::move(room_id));
        }
    };
    body_->on_kick_member =
        [this](std::string room_id, std::string user_id, std::string display_name)
    {
        if (on_kick_member)
        {
            on_kick_member(std::move(room_id), std::move(user_id), std::move(display_name));
        }
    };
    body_->on_ban_member =
        [this](std::string room_id, std::string user_id, std::string display_name)
    {
        if (on_ban_member)
        {
            on_ban_member(std::move(room_id), std::move(user_id), std::move(display_name));
        }
    };
    body_->on_change_power_level = [this](std::string room_id, std::string user_id,
                                          std::string display_name, std::string avatar_url,
                                          std::int64_t current_level, std::int64_t own_level)
    {
        if (on_change_power_level)
        {
            on_change_power_level(std::move(room_id), std::move(user_id), std::move(display_name),
                                  std::move(avatar_url), current_level, own_level);
        }
    };

    close_btn_ = add_child(tk::create_widget<tk::Button>(this, "\xC3\x97", std::function<void()>{},
                                                         tk::Button::Variant::Icon));
    close_btn_->set_icon(kCloseSvg, 16.0f);
    close_btn_->set_accessible_name(tk::tr("Close"));
    settings_btn_ = add_child(tk::create_widget<tk::Button>(
        this, "\xF0\x9F\x94\xA7", std::function<void()>{}, tk::Button::Variant::Icon));
    settings_btn_->set_icon(kWrenchSvg, 16.0f);
    settings_btn_->set_accessible_name(tk::tr("Room settings"));

    close_btn_->set_on_click(
        [this]()
        {
            if (on_close)
            {
                on_close();
            }
        });
    settings_btn_->set_on_click(
        [this]()
        {
            if (on_room_settings_requested)
            {
                on_room_settings_requested();
            }
        });

    // The panel is a closed-by-default overlay. Tie its widget visibility
    // to the open state so the Widget tree's hit-test walks past us entirely
    // when closed — otherwise leave_btn_ (positioned at the bottom-right of
    // panel_rect_) overlaps the compose-bar buttons and silently captures
    // their clicks. Children are skipped because their parent is invisible.
    set_visible(false);
}

// ── public API ────────────────────────────────────────────────────────────

void RoomInfoPanel::open(const tesseract::RoomInfo& info)
{
    const bool was_open = open_;
    open_ = true;
    set_visible(true);
    if (body_)
    {
        body_->open(info);
    }
    // Fire the layout-changed callback so the shell hides native overlays
    // (compose textarea, room search) while the panel covers the canvas.
    if (!was_open && on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanel::refresh_info(const tesseract::RoomInfo& info)
{
    if (body_)
    {
        body_->refresh_info(info);
    }
}

void RoomInfoPanel::close()
{
    const bool was_open = open_;
    open_ = false;
    set_visible(false);
    if (body_)
    {
        body_->close();
    }
    if (was_open && on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomInfoPanel::set_avatar_provider(ImageProvider p)
{
    if (body_)
    {
        body_->set_avatar_provider(std::move(p));
    }
}

void RoomInfoPanel::set_presence_provider(PresenceProvider p)
{
    if (body_)
    {
        body_->set_presence_provider(std::move(p));
    }
}

void RoomInfoPanel::set_default_power_level(std::int64_t level)
{
    if (body_)
    {
        body_->set_default_power_level(level);
    }
}

void RoomInfoPanel::set_member_actions_provider(MemberActionsProvider p)
{
    if (body_)
    {
        body_->set_member_actions_provider(std::move(p));
    }
}

void RoomInfoPanel::set_members(std::vector<tesseract::RoomMember> members)
{
    if (body_)
    {
        body_->set_members(std::move(members));
    }
}

void RoomInfoPanel::set_notification_mode(std::string mode)
{
    if (body_)
    {
        body_->set_notification_mode(std::move(mode));
    }
}

void RoomInfoPanel::set_media_count(int count)
{
    if (body_)
    {
        body_->set_media_count(count);
    }
}

void RoomInfoPanel::set_knock_requests_visible(bool visible)
{
    if (body_)
    {
        body_->set_knock_requests_visible(visible);
    }
}

void RoomInfoPanel::set_invite_visible(bool visible)
{
    if (body_)
    {
        body_->set_invite_visible(visible);
    }
}

tk::TextArea* RoomInfoPanel::topic_field() const
{
    return body_ ? body_->topic_field() : nullptr;
}

std::string RoomInfoPanel::access_name() const
{
    if (!body_)
    {
        return {};
    }
    const std::string& dn = body_->display_name();
    const std::string& tp = body_->topic();
    return tp.empty() ? dn : dn + ": " + tp;
}

void RoomInfoPanel::on_theme_changed(const tk::Theme& t)
{
    // The close/settings icon glyphs are always text_secondary (never the
    // enabled/disabled default Button::paint() would otherwise apply), so
    // re-pin the override whenever the theme (and thus the palette colour
    // behind it) changes.
    if (close_btn_)
    {
        close_btn_->set_icon_color_override(t.palette.text_secondary);
    }
    if (settings_btn_)
    {
        settings_btn_->set_icon_color_override(t.palette.text_secondary);
    }

    // Give them an opaque, theme-matched fill (rather than the default
    // Icon-variant's transparent-at-rest fill), computed as if
    // palette.subtle_hover/subtle_pressed had been alpha-composited over
    // chrome_bg — same visual result those overlays produce elsewhere, just
    // pre-flattened to opaque, since these sit in the fixed header and don't
    // need to let anything show through.
    const auto composite_over_chrome = [&](tk::Color overlay)
    {
        return tk::Color::lerp(t.palette.chrome_bg, overlay.with_alpha(255),
                               static_cast<float>(overlay.a) / 255.0f);
    };
    const tk::Button::FillOverride header_btn_fill{
        t.palette.chrome_bg,
        composite_over_chrome(t.palette.subtle_hover),
        composite_over_chrome(t.palette.subtle_pressed),
    };
    if (close_btn_)
    {
        close_btn_->set_fill_override(header_btn_fill);
    }
    if (settings_btn_)
    {
        settings_btn_->set_fill_override(header_btn_fill);
    }
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size RoomInfoPanel::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints; // fills the entire surface
}

void RoomInfoPanel::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    // Not tk::Widget::arrange(lc, bounds) — it would recursively arrange
    // body_ with the full, un-inset `bounds` first (before the real,
    // header-excluding sub-rect below), corrupting its scroll_y_ clamp.
    // Same fix as ImagePackEditorView::arrange()/RoomSettingsView::arrange().
    bounds_ = bounds;

    backdrop_rect_ = bounds;
    panel_rect_ = {bounds.x + bounds.w - kPanelW, bounds.y, kPanelW, bounds.h};

    const float px = panel_rect_.x;

    // Settings (wrench) and Close buttons: fixed at the top of the panel,
    // never scroll. Settings sits top-left, Close top-right.
    if (settings_btn_)
    {
        settings_btn_->arrange(lc, {px + 8.0f, panel_rect_.y + 8.0f, kHeaderBtnSz, kHeaderBtnSz});
    }
    if (close_btn_)
    {
        close_btn_->arrange(lc, {px + kPanelW - 8.0f - kHeaderBtnSz, panel_rect_.y + 8.0f,
                                 kHeaderBtnSz, kHeaderBtnSz});
    }

    // Everything below the header strip scrolls — body_ owns and clips it.
    const float body_y = panel_rect_.y + kHeaderBarH;
    const float body_h = std::max(0.0f, panel_rect_.h - kHeaderBarH);
    if (body_)
    {
        body_->arrange(lc, {px, body_y, kPanelW, body_h});
    }
}

void RoomInfoPanel::paint_before_children(tk::PaintCtx& ctx)
{
    if (!open_)
    {
        return;
    }

    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;

    // Semi-transparent backdrop
    cv.fill_rect(backdrop_rect_, tk::Color{0, 0, 0, 100});

    // Panel background
    cv.fill_rect(panel_rect_, pal.chrome_bg);

    // 1px left border
    cv.fill_rect({panel_rect_.x, panel_rect_.y, 1.0f, panel_rect_.h}, pal.separator);
}

// ── pointer events ────────────────────────────────────────────────────────

bool RoomInfoPanel::on_pointer_down(tk::Point local)
{
    if (!open_)
    {
        return false;
    }

    const tk::Point w{local.x + bounds().x, local.y + bounds().y};

    if (rect_contains(panel_rect_, w))
    {
        // Let child dispatch (body_/settings_btn_/close_btn_) handle it.
        return false;
    }

    // Backdrop click: consume and remember for on_pointer_up
    press_backdrop_ = true;
    return true;
}

void RoomInfoPanel::on_pointer_up(tk::Point local, bool inside_self)
{
    if (press_backdrop_)
    {
        press_backdrop_ = false;
        if (inside_self)
        {
            const tk::Point w{local.x + bounds().x, local.y + bounds().y};
            if (!rect_contains(panel_rect_, w))
            {
                if (on_close)
                {
                    on_close();
                }
            }
        }
    }
}

} // namespace tesseract::views
