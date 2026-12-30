#include "RoomListView.h"

#include "html_spans.h"
#include "roomlist_unread.h"

#include "icons.h"
#include "media_utils.h"
#include "text_util.h"
#include "tk/animator.h"
#include "tk/i18n.h"
#include "tk/svg.h"
#include "tk/theme.h"
#include <tesseract/settings.h>
#include <tesseract/visual.h>

#include <algorithm>
#include <iterator>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace tesseract::views
{

namespace
{

constexpr float kRoomListRowH = tesseract::visual::kRoomRowHeight;        // 48
constexpr float kRoomListAvatarSize = tesseract::visual::kRoomAvatarSize; // 36
constexpr float kRoomListPadX = 6.0f; // halved from kSpaceMD (12)
constexpr float kRoomListPadY = 4.0f; // halved from kSpaceSM (8)
// Slight left/right margin so room rows don't touch the list edges.
constexpr float kRoomRowOuterPadX = tesseract::visual::kSpaceSM;      // 8
constexpr float kRoomListAvatarGap = tesseract::visual::kSpaceMD;     // 12
constexpr float kBadgeMinW = tesseract::visual::kUnreadBadgeMinWidth; // 20
constexpr float kBadgeBaseH = tesseract::visual::kUnreadBadgeHeight;  // 18
// Sized for the default fonts; grown with the user's font config.
inline float badge_h()
{
    return std::ceil(kBadgeBaseH * tk::font_height_scale(tk::FontRole::UnreadBadge));
}
constexpr float kBadgePadX = 6.0f;
// Quiet-unread dot (rooms with unread messages but no notification).
constexpr float kDotSize = 8.0f;

// Active-room indicator (selected row only): accent wash over the base
// selected fill, plus an inset accent bar flush with the row's left edge
// (mirrors docs/index.html's `.room.active { box-shadow: inset 3px 0 0 0
// var(--accent); }`).
constexpr std::uint8_t kActiveTintAlpha = 40; // ~16% accent wash
constexpr float kActiveBarW = 3.0f;

// Room-row hover-highlight cross-fade duration (see paint_room).
constexpr float kRoomHoverFadeMs = 110.0f;

// Thumbnail chip painted on the right side of image/sticker rows.
constexpr float kThumb = kRoomListRowH - kRoomListPadY * 2.0f; // 40 px — full usable row height
constexpr float kThumbGap = 4.0f;

// Section header row dimensions.
constexpr float kRoomListHeaderBaseH = 28.0f;
// Sized for the default fonts; grown in step with the user's font config.
inline float room_list_header_h()
{
    return std::ceil(kRoomListHeaderBaseH * tk::font_height_scale(tk::FontRole::Caption));
}
constexpr float kHeaderPadX = 10.0f;
constexpr float kHeaderChevronPx = 14.0f; // Lucide chevron-up / chevron-down

// Search header dimensions. Matches LoginView's homeserver-field height.
constexpr float kSearchBarH = 36.0f;
constexpr float kSearchBarInsetX = 6.0f;
constexpr float kSearchBarInsetY = 4.0f;

std::string format_unread(std::uint64_t count)
{
    if (count > 99)
    {
        return "99+";
    }
    return std::to_string(count);
}

// Last-message preview string for a room row (spaces show their topic).
// Extracted from Adapter::paint_room so the sidebar-width pre-measure
// (room_row_content_width) and the row painter build the identical string.
std::string preview_text_for(const tesseract::RoomInfo& room)
{
    if (room.is_space)
    {
        return room.topic;
    }
    // An upgraded room's last message is stale history: say where it went.
    if (!room.successor_room_id.empty())
    {
        return tk::tr("Replaced by a newer room");
    }
    if (room.last_message_kind.empty())
    {
        return {};
    }
    const std::string& kind = room.last_message_kind;
    const std::string& sender = room.last_message_sender_name;
    // Our own messages have no sender name, and need their own sentences: "You"
    // cannot be dropped into one written for a name.
    const bool own = sender.empty();
    auto sent = [&](const char* theirs, const char* mine) -> std::string
    {
        return own ? tk::tr(mine) : tk::trf(tk::tr(theirs), {sender});
    };
    if (kind == "text")
    {
        if (!room.is_direct)
        {
            return tk::trf(tk::tr("{0}: {1}"),
                           {own ? tk::tr("You") : sender, room.last_message_body});
        }
        return room.last_message_body;
    }
    if (kind == "image")
    {
        return sent(tk::N_("{0} sent an image"), tk::N_("You sent an image"));
    }
    if (kind == "video")
    {
        return sent(tk::N_("{0} sent a video"), tk::N_("You sent a video"));
    }
    if (kind == "gif")
    {
        return sent(tk::N_("{0} sent a GIF"), tk::N_("You sent a GIF"));
    }
    if (kind == "file")
    {
        return sent(tk::N_("{0} sent a file"), tk::N_("You sent a file"));
    }
    if (kind == "audio")
    {
        return sent(tk::N_("{0} sent a voice message"), tk::N_("You sent a voice message"));
    }
    if (kind == "sticker")
    {
        return sent(tk::N_("{0} sent a sticker"), tk::N_("You sent a sticker"));
    }
    if (kind == "gallery")
    {
        return sent(tk::N_("{0} sent a gallery"), tk::N_("You sent a gallery"));
    }
    if (kind == "poll")
    {
        return sent(tk::N_("{0} started a poll"), tk::N_("You started a poll"));
    }
    return {};
}

using tesseract::text::name_matches;

} // namespace

// ─────────────────────────────────────────────────────────────────────────

std::vector<tesseract::RoomInfo>
filter_root_rooms(const std::vector<tesseract::RoomInfo>& rooms,
                  const std::unordered_map<std::string, std::vector<std::string>>& sc_cache,
                  bool group_unread_rooms)
{
    // Build the set of rooms that are children of any space.
    std::unordered_set<std::string> in_space;
    for (const auto& r : rooms)
    {
        if (!r.is_space)
        {
            continue;
        }
        auto it = sc_cache.find(r.id);
        if (it != sc_cache.end())
        {
            for (const auto& id : it->second)
            {
                in_space.insert(id);
            }
        }
    }

    std::vector<tesseract::RoomInfo> filtered;
    filtered.reserve(rooms.size());

    // Non-space rooms first.
    for (const auto& r : rooms)
    {
        if (r.is_space)
        {
            continue;
        }
        if (in_space.contains(r.id) && !r.is_favorite)
        {
            // Space-child and not a favorite: include only if group_unread is on
            // and the room has a visible unread indicator.
            if (!group_unread_rooms ||
                unread_style_for(r.notification_count, r.highlight_count, r.unread_count,
                                 r.muted) == UnreadStyle::None)
            {
                continue;
            }
        }
        filtered.push_back(r);
    }

    // Spaces: only top-level spaces (not children of another space) or favorites.
    for (const auto& r : rooms)
    {
        if (r.is_space && (!in_space.contains(r.id) || r.is_favorite))
        {
            filtered.push_back(r);
        }
    }

    return filtered;
}

int classify_room_section(const tesseract::RoomInfo& r, bool group_unread, bool group_inactive,
                          int threshold_days, std::uint64_t now_ms)
{
    // Favorites and Spaces are never moved to Unread or Inactive.
    if (r.is_favorite)
    {
        return RoomListView::kSecFavorites;
    }

    // Unread check runs before Inactive so an inactive+unread room surfaces
    // in the Unread section where the user can find it. Applies to DMs and
    // regular rooms only (not spaces, consistent with Inactive's scope).
    if (group_unread && !r.is_space)
    {
        using tesseract::views::UnreadStyle;
        using tesseract::views::unread_style_for;
        if (unread_style_for(r.notification_count, r.highlight_count, r.unread_count, r.muted) !=
            UnreadStyle::None)
        {
            return RoomListView::kSecUnread;
        }
    }

    // Call rooms have their own section and are mostly call traffic the SDK's
    // latest-event timestamp doesn't see, so they are never Inactive.
    if (group_inactive && !r.is_space && !r.is_call_room && r.last_activity_ts != 0)
    {
        std::uint64_t threshold_ms = static_cast<std::uint64_t>(threshold_days) * 86'400'000ULL;
        if (r.last_activity_ts <= now_ms && now_ms - r.last_activity_ts > threshold_ms)
        {
            return RoomListView::kSecInactive;
        }
    }

    if (!r.is_space && r.is_call_room)
    {
        return RoomListView::kSecCallRooms;
    }

    if (r.is_direct)
    {
        return RoomListView::kSecDMs;
    }
    if (!r.is_space)
    {
        return RoomListView::kSecRooms;
    }
    return RoomListView::kSecSpaces;
}

// ─────────────────────────────────────────────────────────────────────────

class RoomListView::Adapter : public tk::ListAdapter, public tk::ListAdapterAccessibility
{
public:
    explicit Adapter(RoomListView& owner) : owner_(owner)
    {
    }

    std::size_t count() const override
    {
        return owner_.items_.size();
    }

    float measure_row_height(std::size_t index, tk::LayoutCtx&, float /*width*/) override
    {
        if (index >= owner_.items_.size())
        {
            return owner_.row_h_();
        }
        return owner_.items_[index].kind == Item::Kind::Header ? room_list_header_h()
                                                               : owner_.row_h_();
    }

    void paint_row(std::size_t index, tk::PaintCtx& ctx, tk::Rect bounds, bool selected,
                   bool hovered) override
    {
        // Flush all cached layouts when the factory changes (DPI migration).
        if (&ctx.factory != factory_seen_)
        {
            factory_seen_ = &ctx.factory;
            room_cache_.clear();
            for (auto& h : header_cache_)
            {
                h = {};
            }
            preview_metrics_layout_.reset();
        }

        if (index >= owner_.items_.size())
        {
            return;
        }
        const auto& item = owner_.items_[index];

        if (item.kind == Item::Kind::Header)
        {
            paint_header(item, ctx, bounds, hovered);
        }
        else if (item.kind == Item::Kind::Invite)
        {
            if (!owner_.invites_)
            {
                return;
            }
            const auto& inv = *owner_.invites_;
            if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, inv.size()))
            {
                return;
            }
            paint_invite(inv[static_cast<std::size_t>(item.room_idx)], ctx, bounds, selected,
                         hovered);
        }
        else if (item.kind == Item::Kind::SpaceUnjoined)
        {
            const auto& unjoined = owner_.space_unjoined_rooms_;
            if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, unjoined.size()))
            {
                return;
            }
            paint_unjoined_room(unjoined[static_cast<std::size_t>(item.room_idx)], ctx, bounds,
                                selected, hovered);
        }
        else if (item.kind == Item::Kind::Knock)
        {
            if (!owner_.my_knocks_)
            {
                return;
            }
            const auto& knocks = *owner_.my_knocks_;
            if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, knocks.size()))
            {
                return;
            }
            paint_knock_row(knocks[static_cast<std::size_t>(item.room_idx)], ctx, bounds, selected,
                            hovered);
        }
        else
        {
            const auto& rooms = owner_.section_rooms_[item.section];
            if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
            {
                return;
            }
            if (owner_.icon_only_)
            {
                // No horizontal inset: the avatar-only row centres in the
                // whole strip.
                paint_room_icon_only(*rooms[item.room_idx], ctx, bounds, selected, hovered);
            }
            else
            {
                const tk::Rect room_bounds{bounds.x + kRoomRowOuterPadX, bounds.y,
                                           bounds.w - 2.0f * kRoomRowOuterPadX, bounds.h};
                paint_room(*rooms[item.room_idx], ctx, room_bounds, selected, hovered);
            }
        }
    }

    // ── tk::ListAdapterAccessibility ─────────────────────────────────────
    // Mirrors paint_row's item.kind dispatch, but producing accessible
    // role/name/state instead of drawing — see list_view.h's own comment
    // on why rows need this rather than the normal Widget-tree walk.

    tk::Role access_role_for_row(std::size_t index) const override
    {
        if (index >= owner_.items_.size())
        {
            return tk::Role::None;
        }
        // Headers toggle their section's collapsed state on click — expose
        // them as buttons (with expanded state below) rather than plain
        // list items, matching their actual interactive behavior.
        return owner_.items_[index].kind == Item::Kind::Header ? tk::Role::Button
                                                               : tk::Role::ListItem;
    }

    std::string cursor_key(std::size_t index) const override
    {
        if (index >= owner_.items_.size())
        {
            return {};
        }
        const auto& item = owner_.items_[index];
        const auto i = static_cast<std::size_t>(std::max(0, item.room_idx));
        switch (item.kind)
        {
        case Item::Kind::Header:
            return "header:" + std::to_string(item.section);
        case Item::Kind::Invite:
            return owner_.invites_ && i < owner_.invites_->size() ? (*owner_.invites_)[i].room_id
                                                                  : std::string{};
        case Item::Kind::SpaceUnjoined:
            return i < owner_.space_unjoined_rooms_.size() ? owner_.space_unjoined_rooms_[i].room_id
                                                           : std::string{};
        case Item::Kind::Knock:
            return owner_.my_knocks_ && i < owner_.my_knocks_->size()
                       ? (*owner_.my_knocks_)[i].room_id
                       : std::string{};
        case Item::Kind::Room:
            break;
        }
        const auto& rooms = owner_.section_rooms_[item.section];
        return i < rooms.size() ? rooms[i]->id : std::string{};
    }

    std::string access_description_for_row(std::size_t index) const override
    {
        if (index >= owner_.items_.size())
        {
            return {};
        }
        const auto& item = owner_.items_[index];
        if (item.kind != Item::Kind::Room)
        {
            return {};
        }
        const auto& rooms = owner_.section_rooms_[item.section];
        if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
        {
            return {};
        }
        const auto& room = *rooms[item.room_idx];
        std::string out;
        const auto add = [&out](const std::string& part)
        {
            if (!part.empty())
            {
                out += (out.empty() ? std::string() : tk::tr(", ")) + part;
            }
        };
        if (room.highlight_count > 0)
        {
            add(tk::tr("Mentioned"));
        }
        else if (unread_style_for(room.notification_count, room.highlight_count, room.unread_count,
                                  room.muted) != UnreadStyle::None)
        {
            add(tk::tr("Unread"));
        }
        if (room.muted)
        {
            add(tk::tr("Muted"));
        }
        if (room.has_active_call)
        {
            add(tk::tr("Call in progress"));
        }
        if (!owner_.compact_ && !room.last_message_kind.empty())
        {
            add(preview_text_for(room));
        }
        return out;
    }

    std::string access_name_for_row(std::size_t index) const override
    {
        if (index >= owner_.items_.size())
        {
            return {};
        }
        const auto& item = owner_.items_[index];

        if (item.kind == Item::Kind::Header)
        {
            // Same title construction as paint_header (counts for
            // Invitations/Inactive, plain translated title otherwise) —
            // kept in sync manually since paint_header's version is
            // embedded inline in a larger paint routine.
            if (item.section == RoomListView::kSecInvites)
            {
                const std::size_t n = owner_.invites_ ? owner_.invites_->size() : 0u;
                return tk::trf(tk::tr("Invitations ({0})"), {std::to_string(n)});
            }
            if (item.section == RoomListView::kSecInactive)
            {
                const std::size_t n = owner_.section_rooms_[kSecInactive].size();
                return tk::trf(tk::tr("Inactive ({0})"), {std::to_string(n)});
            }
            return tk::tr(RoomListView::kSectionTitles[item.section]);
        }
        if (item.kind == Item::Kind::Invite)
        {
            if (!owner_.invites_ || item.room_idx < 0 ||
                std::cmp_greater_equal(item.room_idx, owner_.invites_->size()))
            {
                return {};
            }
            const auto& inv = (*owner_.invites_)[static_cast<std::size_t>(item.room_idx)];
            return inv.room_name.empty() ? tk::tr("Invitation") : inv.room_name;
        }
        if (item.kind == Item::Kind::SpaceUnjoined)
        {
            const auto& unjoined = owner_.space_unjoined_rooms_;
            if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, unjoined.size()))
            {
                return {};
            }
            const auto& s = unjoined[static_cast<std::size_t>(item.room_idx)];
            // Empty name means the summary hasn't been fetched yet — see
            // on_unjoined_room_summary_needed's own doc comment.
            return s.name.empty() ? tk::tr("Loading…") : s.name;
        }
        if (item.kind == Item::Kind::Knock)
        {
            if (!owner_.my_knocks_ || item.room_idx < 0 ||
                std::cmp_greater_equal(item.room_idx, owner_.my_knocks_->size()))
            {
                return {};
            }
            const auto& k = (*owner_.my_knocks_)[static_cast<std::size_t>(item.room_idx)];
            return k.room_name.empty() ? k.room_id : k.room_name;
        }
        const auto& rooms = owner_.section_rooms_[item.section];
        if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
        {
            return {};
        }
        const auto& room = *rooms[item.room_idx];
        return room.name.empty() ? room.id : room.name; // as painted
    }

    tk::AccessState access_state_for_row(std::size_t index) const override
    {
        tk::AccessState state;
        if (index >= owner_.items_.size())
        {
            return state;
        }
        const auto& item = owner_.items_[index];
        if (item.kind == Item::Kind::Header)
        {
            state.expanded = !owner_.collapsed_[item.section];
        }
        return state;
    }

    // Mirrors on_row_clicked exactly — both routed through the same
    // owner_.activate_row_() so a header-collapse toggle, an invite/
    // unjoined-room pick, or a room switch can't drift between the mouse
    // and AT-client activation paths.
    bool access_activate_row(std::size_t index) override
    {
        if (index >= owner_.items_.size())
        {
            return false;
        }
        owner_.activate_row_(index);
        return true;
    }

private:
    // ── Hover-highlight cross-fade (room rows only — see paint_room) ───────
    // Selection is instant (a deliberate navigation action); only the
    // passive hover highlight eases in/out, matching Slack/Discord. Built
    // on the shared tk::FloatTween (tk/animator.h) rather than a bespoke
    // per-view timer.
    std::unordered_map<std::string, tk::FloatTween> hover_fade_;

    float update_hover_fade(const std::string& key, bool target_on)
    {
        if (key.empty())
        {
            return target_on ? 1.0f : 0.0f;
        }
        auto& tween = hover_fade_[key];
        tween.set_target(target_on ? 1.0f : 0.0f);
        const float value = tween.step(kRoomHoverFadeMs);
        if (!target_on && !tween.still_animating())
        {
            // Settled at rest: an absent entry reads the same 0, so drop it
            // rather than keep one per room ever hovered.
            hover_fade_.erase(key);
            return value;
        }
        if (tween.still_animating())
        {
            // RoomListView is always a root widget in the live app
            // (create_root_widget<RoomListView>(host) in MainAppWidget) —
            // host() is only ever null in unit tests that construct one
            // detached (see the constructor's doc comment).
            if (auto* h = owner_.host())
            {
                h->request_repaint();
            }
        }
        return value;
    }

    // ── Per-room text-layout cache ────────────────────────────────────────
    struct RoomRowCache
    {
        // key — if any field differs the layouts are rebuilt
        std::string display_name;
        float text_w = -1.f;
        std::string preview;
        std::string badge_text;
        bool unread = false; // bold title when there are unreads
        // cached layouts (nullptr when not applicable for this row)
        std::unique_ptr<tk::TextLayout> name_layout;
        std::unique_ptr<tk::TextLayout> preview_layout;
        std::unique_ptr<tk::TextLayout> badge_layout;
    };

    // ── Per-section header text-layout cache ─────────────────────────────
    struct HeaderRowCache
    {
        // key
        std::string title; // full rendered title string
        bool collapsed = false;
        std::uint64_t section_unread = 0;
        bool section_mention = false;
        bool section_quiet_unread = false;
        bool valid = false; // false forces rebuild on first use
        // cached layouts
        std::unique_ptr<tk::TextLayout> title_layout;
        tk::IconCache chevron_icon; // reset on rebuild: keyed on tint/size, not SVG
        std::unique_ptr<tk::TextLayout> badge_layout; // nullptr when unread == 0
    };

    void paint_header(const Item& item, tk::PaintCtx& ctx, tk::Rect bounds, bool hovered)
    {
        ctx.canvas.fill_rect(bounds, hovered ? ctx.theme.palette.section_header_hover
                                             : ctx.theme.palette.section_header_bg);
        if (hovered)
        {
            tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, bounds);
        }

        // Build the title string. Invitations and Inactive sections include counts.
        std::string title_str;
        if (item.section == RoomListView::kSecInvites)
        {
            const std::size_t n = owner_.invites_ ? owner_.invites_->size() : 0u;
            title_str = tk::trf(tk::tr("Invitations ({0})"), {std::to_string(n)});
        }
        else if (item.section == RoomListView::kSecInactive)
        {
            const std::size_t n = owner_.section_rooms_[kSecInactive].size();
            title_str = tk::trf(tk::tr("Inactive ({0})"), {std::to_string(n)});
        }
        else if (item.section == RoomListView::kSecKnocks)
        {
            const std::size_t n = owner_.my_knocks_ ? owner_.my_knocks_->size() : 0u;
            title_str = tk::trf(tk::tr("Requests to Join ({0})"), {std::to_string(n)});
        }
        else
        {
            title_str = tk::tr(RoomListView::kSectionTitles[item.section]);
        }
        const std::string& title = title_str;
        bool collapsed = owner_.collapsed_[item.section];

        // Sum notification counts and check for mentions (badge when collapsed).
        // Invitations have no unread badge.
        std::uint64_t section_unread = 0;
        bool section_mention = false;
        bool section_quiet_unread = false;
        if (collapsed && item.section != RoomListView::kSecInvites &&
            item.section != RoomListView::kSecKnocks)
        {
            for (const auto* r : owner_.section_rooms_[item.section])
            {
                section_unread += r->notification_count;
                section_mention = section_mention || (r->highlight_count > 0);
                section_quiet_unread =
                    section_quiet_unread ||
                    unread_style_for(r->notification_count, r->highlight_count, r->unread_count,
                                     r->muted) == UnreadStyle::Dot;
            }
        }

        // Rebuild layouts when any key field changes.
        auto& cache = header_cache_[item.section];
        if (!cache.valid || cache.title != title || cache.collapsed != collapsed ||
            cache.section_unread != section_unread || cache.section_mention != section_mention ||
            cache.section_quiet_unread != section_quiet_unread)
        {
            cache.title = title;
            cache.collapsed = collapsed;
            cache.section_unread = section_unread;
            cache.section_mention = section_mention;
            cache.section_quiet_unread = section_quiet_unread;
            cache.valid = true;

            tk::TextStyle ts{};
            ts.role = tk::FontRole::Caption;
            cache.title_layout = ctx.factory.build_text(title, ts);

            cache.chevron_icon = tk::IconCache{};

            if (collapsed && section_unread > 0)
            {
                tk::TextStyle bs{};
                bs.role = tk::FontRole::UnreadBadge;
                cache.badge_layout = ctx.factory.build_text(format_unread(section_unread), bs);
            }
            else
            {
                cache.badge_layout = nullptr;
            }
        }

        // Draw from cache — same geometry as before.
        float chevron_x = bounds.x + bounds.w - kHeaderPadX;
        if (cache.title_layout)
        {
            float ty = bounds.y + (bounds.h - cache.title_layout->measure().h) * 0.5f;
            ctx.canvas.draw_text(*cache.title_layout, {bounds.x + kHeaderPadX, ty},
                                 ctx.theme.palette.text_primary);
        }
        // Accordion convention (chevron sits at the trailing edge): down =
        // collapsed, up = expanded.
        chevron_x -= kHeaderChevronPx;
        cache.chevron_icon.draw(ctx.canvas, ctx.factory,
                                collapsed ? std::span<const std::uint8_t>(kChevronDownSvg)
                                          : std::span<const std::uint8_t>(kChevronUpSvg),
                                {chevron_x, bounds.y, kHeaderChevronPx, bounds.h}, kHeaderChevronPx,
                                ctx.theme.palette.text_muted);
        if (collapsed && section_unread > 0 && cache.badge_layout)
        {
            tk::Size ts2 = cache.badge_layout->measure();
            float pill_w = std::max(kBadgeMinW, ts2.w + kBadgePadX * 2);
            tk::Rect pill{chevron_x - kBadgePadX - pill_w, bounds.y + (bounds.h - badge_h()) * 0.5f,
                          pill_w, badge_h()};
            const tk::Color sec_pill_bg =
                section_mention ? ctx.theme.palette.accent : ctx.theme.palette.unread_bg;
            const tk::Color sec_pill_text =
                section_mention ? ctx.theme.palette.text_on_accent : ctx.theme.palette.unread_text;
            ctx.canvas.fill_rounded_rect(pill, (badge_h() * 0.5f), sec_pill_bg);
            ctx.canvas.draw_text(
                *cache.badge_layout,
                {pill.x + (pill.w - ts2.w) * 0.5f, pill.y + (pill.h - ts2.h) * 0.5f},
                sec_pill_text);
        }
        else if (collapsed && section_quiet_unread)
        {
            // No notifying rooms, but some collapsed room has quiet unread:
            // mirror the per-row dot on the section header.
            tk::Rect dot{chevron_x - kBadgePadX - kDotSize, bounds.y + (bounds.h - kDotSize) * 0.5f,
                         kDotSize, kDotSize};
            ctx.canvas.fill_rounded_rect(dot, kDotSize * 0.5f, ctx.theme.palette.unread_bg);
        }
    }

    // Compact rows drop the last-message preview, so show it (under the room
    // name) as a tooltip while the row is hovered. Re-asserted every frame the
    // row paints hovered (a repeat with unchanged text is a no-op); hidden the
    // first frame it paints un-hovered.
    void update_compact_tooltip_(const tesseract::RoomInfo& room, tk::PaintCtx& ctx,
                                 tk::Rect bounds, bool hovered)
    {
        tk::Host* h = ctx.host ? ctx.host : owner_.host();
        if (!h)
        {
            return;
        }
        if (owner_.compact_ && hovered)
        {
            const std::string preview = preview_text_for(room);
            if (!preview.empty())
            {
                const std::string name = room.name.empty() ? room.id : room.name;
                h->show_tooltip(&owner_, name + "\n" + preview, bounds);
                tooltip_room_id_ = room.id;
                return;
            }
        }
        if (tooltip_room_id_ == room.id)
        {
            h->hide_tooltip(&owner_);
            tooltip_room_id_.clear();
        }
    }

    std::string tooltip_room_id_;

    void paint_room(const tesseract::RoomInfo& room, tk::PaintCtx& ctx, tk::Rect bounds,
                    bool selected, bool hovered)
    {
        update_compact_tooltip_(room, ctx, bounds, hovered);

        // Row background — selection > hover > base sidebar fill. Inset a
        // few px from the row's left/right edges and round the corners so
        // the highlight floats within the row rather than touching the
        // sidebar edges (matches Slack/Discord room-list conventions).
        // Selection is instant; the passive hover fill eases in/out.
        if (selected)
        {
            const tk::Rect highlight{bounds.x + tesseract::visual::kSpaceXS, bounds.y,
                                     bounds.w - 2.0f * tesseract::visual::kSpaceXS, bounds.h};
            ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM,
                                         ctx.theme.palette.sidebar_selected);
            // Wash the accent colour over the base fill so the active room
            // reads more strongly than a merely-hovered one.
            ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM,
                                         ctx.theme.palette.accent.with_alpha(kActiveTintAlpha));

            // Active-room indicator: mirrors the web build's
            // `box-shadow: inset 3px 0 0 0 accent` (docs/index.html
            // .room.active). An inset shadow with a pure horizontal offset
            // and no blur/spread is exactly "the box, minus the same box
            // shifted right by the offset" — so paint it that way: flood
            // the highlight with solid accent, then repaint everything
            // from `kActiveBarW` inward with the composite colour that
            // would otherwise show there (base fill + accent wash). Because
            // the punch-out rect shares the same corner radius, its own
            // rounded corners exactly reproduce the shifted box's boundary,
            // so the remaining sliver tapers through the corners exactly
            // like the CSS version — no per-pixel math, no banding.
            const tk::Color composite =
                tk::Color::lerp(ctx.theme.palette.sidebar_selected, ctx.theme.palette.accent,
                                kActiveTintAlpha / 255.0f);
            ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM,
                                         tk::on_selected(ctx.theme, ctx.theme.palette.accent));
            const tk::Rect punch{highlight.x + kActiveBarW, highlight.y, highlight.w - kActiveBarW,
                                 highlight.h};
            ctx.canvas.fill_rounded_rect(punch, tesseract::visual::kRadiusSM, composite);
        }
        else
        {
            const float fade = update_hover_fade(room.id, hovered);
            if (fade > 0.0f)
            {
                const tk::Rect highlight{bounds.x + tesseract::visual::kSpaceXS, bounds.y,
                                         bounds.w - 2.0f * tesseract::visual::kSpaceXS, bounds.h};
                const tk::Color fill = ctx.theme.palette.sidebar_hover.with_alpha(
                    static_cast<std::uint8_t>(fade * 255.0f));
                ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM, fill);
                tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, highlight,
                                           tesseract::visual::kRadiusSM);
            }
        }

        // Contents of a selected row sit on the selection fill; in High
        // Contrast that is Highlight, so text/badges/icons use the inverse.
        const auto pal = tk::row_palette(ctx.theme, selected);
        const bool hc_sel = selected && ctx.theme.high_contrast;

        // Avatar circle (left-aligned, vertically centred).
        float avatar_cx = bounds.x + kRoomListPadX + owner_.avatar_size_() * 0.5f;
        float avatar_cy = bounds.y + bounds.h * 0.5f;

        const tk::Image* avatar = nullptr;
        const std::string& av_mxc = room.effective_avatar_url();
        if (owner_.avatar_provider_ && !av_mxc.empty())
        {
            avatar = owner_.avatar_provider_(av_mxc);
            // Lazy fetch: this row is being painted, so it's visible — request
            // the avatar on a cache miss. Collapsed / off-screen rooms never
            // reach paint, so they never trigger a fetch.
            if (!avatar && owner_.on_room_avatar_needed)
            {
                owner_.on_room_avatar_needed(room);
            }
        }

        draw_avatar(ctx.canvas, avatar, {avatar_cx, avatar_cy}, owner_.avatar_size_(), room.name,
                    pal.avatar_initials_bg, pal.avatar_initials_text);

        // Presence dot — bottom-right of avatar, DM rooms only.
        if (!room.dm_counterpart_user_id.empty() && owner_.presence_provider_)
        {
            const auto ps = owner_.presence_provider_(room.dm_counterpart_user_id);
            tk::Color dot_color{};
            bool show_dot = true;
            if (ps == tesseract::PresenceState::Online)
            {
                dot_color = hc_sel ? pal.selected_text : pal.presence_online;
            }
            else if (ps == tesseract::PresenceState::Unavailable)
            {
                dot_color = hc_sel ? pal.selected_text : pal.presence_unavailable;
            }
            else
            {
                show_dot = false;
            }
            if (show_dot)
            {
                constexpr float kDotD = 8.0f;
                constexpr float kRing = 2.0f;
                const float outer_d = kDotD + kRing * 2.0f;
                const float dot_cx = avatar_cx + owner_.avatar_size_() * 0.5f;
                const float dot_cy = avatar_cy + owner_.avatar_size_() * 0.5f;
                const tk::Color ring_col = selected  ? pal.sidebar_selected
                                           : hovered ? pal.sidebar_hover
                                                     : pal.sidebar_bg;
                ctx.canvas.fill_rounded_rect(
                    {dot_cx - outer_d * 0.5f, dot_cy - outer_d * 0.5f, outer_d, outer_d},
                    outer_d * 0.5f, ring_col);
                ctx.canvas.fill_rounded_rect(
                    {dot_cx - kDotD * 0.5f, dot_cy - kDotD * 0.5f, kDotD, kDotD}, kDotD * 0.5f,
                    dot_color);
                // High Contrast, selected row: both states are the same colour
                // on Highlight, so show "away" as a ring.
                if (hc_sel && ps == tesseract::PresenceState::Unavailable)
                {
                    constexpr float kHole = 4.0f;
                    ctx.canvas.fill_rounded_rect(
                        {dot_cx - kHole * 0.5f, dot_cy - kHole * 0.5f, kHole, kHole}, kHole * 0.5f,
                        ring_col);
                }
            }
        }

        // Text column geometry.
        float text_x = bounds.x + kRoomListPadX + owner_.avatar_size_() + kRoomListAvatarGap;
        float text_w = bounds.w - (text_x - bounds.x) - kRoomListPadX;

        // Reserve space for the badge (heuristic width keeps text_w stable
        // across frames so the name/preview layouts aren't rebuilt every time
        // the notification count increments by 1).
        const UnreadStyle unread_style = unread_style_for(
            room.notification_count, room.highlight_count, room.unread_count, room.muted);
        const bool show_count =
            unread_style == UnreadStyle::Count || unread_style == UnreadStyle::Mention;
        const bool show_dot = unread_style == UnreadStyle::Dot;

        float badge_width = 0;
        std::string badge_text;
        if (show_count)
        {
            badge_text = format_unread(room.notification_count);
            badge_width =
                std::max(kBadgeMinW, kBadgePadX * 2 + 7.0f * static_cast<float>(badge_text.size()));
            text_w -= (badge_width + kRoomListPadX);
        }
        else if (show_dot)
        {
            badge_width = kDotSize; // reserve the right-aligned dot slot
            text_w -= (badge_width + kRoomListPadX);
        }
        // Reserve space for the active-call indicator (phone icon, right-aligned
        // to the right of the badge/dot slot).
        constexpr float kCallIconPx = 14.0f;
        constexpr float kCallIconGap = 4.0f;
        const float call_icon_w = room.has_active_call ? kCallIconPx + kCallIconGap : 0.f;
        text_w -= call_icon_w;
        text_w = std::max<float>(text_w, 0);

        const bool compact = owner_.compact_;
        bool has_preview = !compact && !room.last_message_kind.empty();

        // Thumbnail lookup.
        const tk::Image* thumb = nullptr;
        std::string thumb_url;
        const bool is_own_sender = room.last_message_sender_name.empty();
        const bool media_ok = !owner_.media_allowed_provider_ ||
                              owner_.media_allowed_provider_(room.id, is_own_sender);
        if (!compact && !room.is_space && room.successor_room_id.empty() && has_preview &&
            owner_.sticker_provider_ && media_ok)
        {
            const std::string& kind = room.last_message_kind;
            thumb_url = kind == "sticker"
                            ? room.last_message_sticker_url
                            : (kind == "image" ? room.last_message_thumbnail_url : std::string{});
            if (!thumb_url.empty())
            {
                thumb = owner_.sticker_provider_(thumb_url);
            }
        }

        if (thumb)
        {
            text_w -= (owner_.thumb_() + kThumbGap);
            text_w = std::max<float>(text_w, 0);
        }

        // Build preview string (cheap string ops, no TextLayout allocation).
        // Shared with room_row_content_width()'s pre-measure via
        // preview_text_for(). has_preview keeps its earlier "room has any
        // last_message_kind" value for non-space rows (drives the thumbnail
        // path + name centring even for a kind we render no text for); only
        // spaces recompute it from the topic string.
        std::string preview = compact ? std::string{} : preview_text_for(room);
        if (!compact && (room.is_space || !room.successor_room_id.empty()))
        {
            has_preview = !preview.empty();
        }

        // ── Text-layout cache lookup / rebuild ────────────────────────────
        // build_text is expensive (font shaping + measurement); we rebuild
        // only when the inputs that determine the layout actually change.
        const std::string display_name = room.name.empty() ? room.id : room.name;
        const bool unread = unread_style != UnreadStyle::None;
        auto& cache = room_cache_[room.id];

        if (cache.display_name != display_name || cache.text_w != text_w ||
            cache.preview != preview || cache.badge_text != badge_text || cache.unread != unread)
        {
            cache.display_name = display_name;
            cache.text_w = text_w;
            cache.preview = preview;
            cache.badge_text = badge_text;
            cache.unread = unread;

            // Unread rooms get a semibold title (SidebarName is the Body
            // point-size at DemiBold weight); read rooms stay regular Body.
            tk::TextStyle name_style{};
            name_style.role = unread ? tk::FontRole::SidebarName : tk::FontRole::Body;
            name_style.trim = tk::TextTrim::Ellipsis;
            name_style.max_width = text_w;
            cache.name_layout = ctx.factory.build_text(display_name, name_style);

            if (!preview.empty())
            {
                tk::TextStyle prev_style{};
                prev_style.role = tk::FontRole::SidebarPreview;
                prev_style.trim = tk::TextTrim::Ellipsis;
                prev_style.max_width = text_w;

                // build_text folds hard line breaks for wrap=false styles
                // internally (see tk::fold_hard_breaks_utf8) so a multi-line
                // message body still renders on one line; build_rich_text
                // does not do this for us, so fold before segmenting.
                tk::TextSpan whole;
                whole.text = tk::fold_hard_breaks_utf8(preview);
                cache.preview_layout = ctx.factory.build_rich_text(
                    tesseract::views::segment_emoji_runs(whole), prev_style);
            }
            else
            {
                cache.preview_layout = nullptr;
            }

            if (!badge_text.empty())
            {
                tk::TextStyle badge_style{};
                badge_style.role = tk::FontRole::UnreadBadge;
                cache.badge_layout = ctx.factory.build_text(badge_text, badge_style);
            }
            else
            {
                cache.badge_layout = nullptr;
            }
        }

        // ── Draw from cache ───────────────────────────────────────────────
        if (cache.name_layout)
        {
            // Clip to the name's band (top half of the row when a preview
            // sits below it, else the whole row) so a large inline-emoji
            // glyph in the name — which overshoots the reported one-line
            // box — can't bleed into the preview line or the next row.
            const tk::Rect name_band{text_x, bounds.y, text_w,
                                     has_preview ? bounds.h * 0.5f : bounds.h};
            float name_y = bounds.y + (name_band.h - cache.name_layout->measure().h) * 0.5f;
            tk::ClipScope clip(ctx.canvas, name_band);
            ctx.canvas.draw_text(*cache.name_layout, {text_x, name_y}, pal.text_primary);
        }

        if (has_preview)
        {
            if (cache.preview_layout)
            {
                if (!preview_metrics_layout_)
                {
                    tk::TextStyle metrics_style{};
                    metrics_style.role = tk::FontRole::SidebarPreview;
                    // Must match prev_style's trim (Ellipsis) below: on
                    // macOS, CTLayout::ascent() returns a genuinely
                    // different value (true typographic ascent vs. full box
                    // height) depending on whether the layout is single-line
                    // elided, so the reference and real layout need to take
                    // the same code path for their ascent()s to be
                    // comparable.
                    metrics_style.trim = tk::TextTrim::Ellipsis;
                    preview_metrics_layout_ = ctx.factory.build_text(" ", metrics_style);
                }

                tk::Rect preview_area{text_x, bounds.y + bounds.h * 0.5f, text_w, bounds.h * 0.5f};
                // An inline-emoji run inflates measure()/ascent() (it's
                // taller than plain SidebarPreview text), so centering by the
                // *actual* layout's height would move its baseline — and with
                // it the surrounding regular text — down whenever an emoji is
                // present. Anchor the baseline instead at the fixed spot a
                // plain (no-emoji) preview line would occupy — from
                // preview_metrics_layout_, which never varies with content —
                // then offset the real layout so *its* baseline lands there
                // too. The emoji's extra height then only grows upward from
                // an unmoved baseline, clipped by preview_area.
                const float baseline_y =
                    preview_area.y +
                    (preview_area.h - preview_metrics_layout_->measure().h) * 0.5f +
                    preview_metrics_layout_->ascent();
                const float prev_y = baseline_y - cache.preview_layout->ascent();
                tk::ClipScope clip(ctx.canvas, preview_area);
                ctx.canvas.draw_text(*cache.preview_layout, {text_x, prev_y}, pal.text_secondary);
            }

            if (thumb)
            {
                float thumb_right = bounds.x + bounds.w - kRoomListPadX - call_icon_w -
                                    (badge_width > 0 ? badge_width + kRoomListPadX : 0.0f);
                float iw =
                    thumb->width() > 0 ? static_cast<float>(thumb->width()) : owner_.thumb_();
                float ih =
                    thumb->height() > 0 ? static_cast<float>(thumb->height()) : owner_.thumb_();
                float s = std::min(owner_.thumb_() / iw, owner_.thumb_() / ih);
                float fw = iw * s;
                float fh = ih * s;
                tk::Rect dst{thumb_right - owner_.thumb_() + (owner_.thumb_() - fw) * 0.5f,
                             bounds.y + (bounds.h - fh) * 0.5f, fw, fh};
                ctx.canvas.draw_image(*thumb, dst);
                if (ctx.anim_damage)
                {
                    ctx.anim_damage->note_image(tk::CacheKey::media(thumb_url), dst);
                }
            }
        }

        if (!badge_text.empty() && cache.badge_layout)
        {
            tk::Size badge_sz = cache.badge_layout->measure();
            float pill_w = std::max(kBadgeMinW, badge_sz.w + kBadgePadX * 2);
            tk::Rect pill{bounds.x + bounds.w - kRoomListPadX - call_icon_w - pill_w,
                          bounds.y + (bounds.h - badge_h()) * 0.5f, pill_w, badge_h()};
            const bool is_mention = room.highlight_count > 0;
            const tk::Color pill_bg = is_mention ? pal.accent : pal.unread_bg;
            const tk::Color pill_text = is_mention ? pal.text_on_accent : pal.unread_text;
            ctx.canvas.fill_rounded_rect(pill, (badge_h() * 0.5f), pill_bg);
            ctx.canvas.draw_text(
                *cache.badge_layout,
                {pill.x + (pill.w - badge_sz.w) * 0.5f, pill.y + (pill.h - badge_sz.h) * 0.5f},
                pill_text);
        }
        else if (show_dot)
        {
            // Quiet unread (messages but no notification): a small neutral dot
            // where the count pill would sit.
            tk::Rect dot{bounds.x + bounds.w - kRoomListPadX - call_icon_w - kDotSize,
                         bounds.y + (bounds.h - kDotSize) * 0.5f, kDotSize, kDotSize};
            ctx.canvas.fill_rounded_rect(dot, kDotSize * 0.5f, pal.unread_bg);
        }

        if (room.has_active_call)
        {
            tk::Rect icon_box{bounds.x + bounds.w - kRoomListPadX - kCallIconPx,
                              bounds.y + (bounds.h - kCallIconPx) * 0.5f, kCallIconPx, kCallIconPx};
            owner_.call_icon_.draw(ctx.canvas, ctx.factory, kPhoneSvg, icon_box, kCallIconPx,
                                   pal.accent);
        }
    }

    // ── Icon-only (collapsed sidebar) room row ────────────────────────────
    // Just the avatar, centred in the strip, plus a selection / hover
    // affordance and a corner unread indicator. The full row is shown on
    // hover as a flyout (RoomListView::paint_overlay).
    void paint_room_icon_only(const tesseract::RoomInfo& room, tk::PaintCtx& ctx, tk::Rect bounds,
                              bool selected, bool hovered)
    {
        const auto& pal = ctx.theme.palette;
        const float av = owner_.avatar_size_(); // 36
        const float cx = bounds.x + bounds.w * 0.5f;
        const float cy = bounds.y + bounds.h * 0.5f;

        const float fade = selected ? 1.0f : update_hover_fade(room.id, hovered);
        if (selected || fade > 0.0f)
        {
            constexpr float kPad = 4.0f;
            const tk::Rect hl{cx - av * 0.5f - kPad, cy - av * 0.5f - kPad, av + kPad * 2.0f,
                              av + kPad * 2.0f};
            if (selected)
            {
                ctx.canvas.fill_rounded_rect(hl, tesseract::visual::kRadiusSM,
                                             pal.sidebar_selected);
                ctx.canvas.fill_rounded_rect(hl, tesseract::visual::kRadiusSM,
                                             pal.accent.with_alpha(kActiveTintAlpha));
                ctx.canvas.fill_rect({bounds.x, bounds.y, kActiveBarW, bounds.h}, pal.accent);
            }
            else
            {
                ctx.canvas.fill_rounded_rect(
                    hl, tesseract::visual::kRadiusSM,
                    pal.sidebar_hover.with_alpha(static_cast<std::uint8_t>(fade * 255.0f)));
                tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, hl, tesseract::visual::kRadiusSM);
            }
        }

        const tk::Image* avatar = nullptr;
        const std::string& av_mxc = room.effective_avatar_url();
        if (owner_.avatar_provider_ && !av_mxc.empty())
        {
            avatar = owner_.avatar_provider_(av_mxc);
            if (!avatar && owner_.on_room_avatar_needed)
            {
                owner_.on_room_avatar_needed(room);
            }
        }
        draw_avatar(ctx.canvas, avatar, {cx, cy}, av, room.name, pal.avatar_initials_bg,
                    pal.avatar_initials_text);

        const UnreadStyle us = unread_style_for(room.notification_count, room.highlight_count,
                                                room.unread_count, room.muted);
        if (us != UnreadStyle::None)
        {
            const bool mention = us == UnreadStyle::Mention || room.highlight_count > 0;
            const bool count = us == UnreadStyle::Count || us == UnreadStyle::Mention;
            const float d = count ? 10.0f : kDotSize;
            const float dx = cx + av * 0.5f - d;
            const float dy = cy - av * 0.5f;
            ctx.canvas.fill_rounded_rect({dx - 2.0f, dy - 2.0f, d + 4.0f, d + 4.0f},
                                         (d + 4.0f) * 0.5f, pal.sidebar_bg);
            ctx.canvas.fill_rounded_rect({dx, dy, d, d}, d * 0.5f,
                                         mention ? pal.accent : pal.unread_bg);
        }
    }

public:
    void clear_row_caches()
    {
        room_cache_.clear();
    }

    // Forget the hover fade of rooms that are no longer in `rooms`.
    void prune_hover_fade(const std::vector<tesseract::RoomInfo>& rooms)
    {
        for (auto it = hover_fade_.begin(); it != hover_fade_.end();)
        {
            const bool present = std::any_of(rooms.begin(), rooms.end(),
                                             [&](const tesseract::RoomInfo& r)
                                             {
                                                 return r.id == it->first;
                                             });
            it = present ? std::next(it) : hover_fade_.erase(it);
        }
    }

    // Width (row-local, includes the outer inset) needed to render `room`'s
    // name + last-message preview with no ellipsis. Used by
    // RoomListView::longest_visible_row_width() and the icon-only hover flyout.
    float room_row_content_width(tk::CanvasFactory& factory, const tk::Theme&,
                                 const tesseract::RoomInfo& room)
    {
        const std::string name = room.name.empty() ? room.id : room.name;
        const UnreadStyle us = unread_style_for(room.notification_count, room.highlight_count,
                                                room.unread_count, room.muted);
        const bool unread = us != UnreadStyle::None;

        tk::TextStyle ns{};
        ns.role = unread ? tk::FontRole::SidebarName : tk::FontRole::Body;
        auto nl = factory.build_text(name, ns);
        float content = nl ? nl->measure().w : 0.0f;

        const std::string preview = owner_.compact_ ? std::string{} : preview_text_for(room);
        if (!preview.empty())
        {
            tk::TextStyle ps{};
            ps.role = tk::FontRole::SidebarPreview;
            tk::TextSpan whole;
            whole.text = tk::fold_hard_breaks_utf8(preview);
            auto pl = factory.build_rich_text(tesseract::views::segment_emoji_runs(whole), ps);
            if (pl)
            {
                content = std::max(content, pl->measure().w);
            }
        }

        return 2.0f * kRoomRowOuterPadX + kRoomListPadX + owner_.avatar_size_() +
               kRoomListAvatarGap + std::ceil(content) + kRoomListPadX + kBadgeMinW + kRoomListPadX;
    }

    // Paint one full (non-icon-only) room row into `bounds` regardless of the
    // owner's current mode — used for the icon-only hover flyout.
    void paint_room_row_expanded(const tesseract::RoomInfo& room, tk::PaintCtx& ctx,
                                 tk::Rect bounds, bool selected)
    {
        const bool saved = owner_.icon_only_;
        owner_.icon_only_ = false;
        paint_room(room, ctx, bounds, selected, /*hovered=*/false);
        owner_.icon_only_ = saved;
    }

private:
    void paint_invite(const tesseract::InviteInfo& inv, tk::PaintCtx& ctx, tk::Rect bounds,
                      bool selected, bool hovered)
    {
        const auto pal = tk::row_palette(ctx.theme, selected);

        // Row background — same treatment as room rows.
        if (selected || hovered)
        {
            const tk::Color fill =
                selected ? ctx.theme.palette.sidebar_selected : ctx.theme.palette.sidebar_hover;
            const tk::Rect highlight{bounds.x + tesseract::visual::kSpaceXS, bounds.y,
                                     bounds.w - 2.0f * tesseract::visual::kSpaceXS, bounds.h};
            ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM, fill);
            if (!selected)
            {
                tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, highlight,
                                           tesseract::visual::kRadiusSM);
            }
            if (selected)
            {
                // Selection here is otherwise color-fill-only, at a
                // deliberately subtle contrast — mirror paint_room()'s
                // accent left bar so it isn't the sole cue.
                tk::ClipScope clip(ctx.canvas, highlight, tesseract::visual::kRadiusSM);
                ctx.canvas.fill_rect({highlight.x, highlight.y, kActiveBarW, highlight.h},
                                     pal.accent);
            }
        }

        // Avatar circle (left-aligned, vertically centred).
        float avatar_cx = bounds.x + kRoomListPadX + owner_.avatar_size_() * 0.5f;
        float avatar_cy = bounds.y + bounds.h * 0.5f;

        // DM invite: show inviter avatar. Group invite: show room avatar.
        const std::string& av_mxc = inv.is_direct ? inv.inviter_avatar_url : inv.room_avatar_url;
        // Fallback initials text: inviter name for DM, room name for group.
        const std::string& initials_name =
            inv.is_direct ? (inv.inviter_display_name.empty() ? inv.inviter_user_id
                                                              : inv.inviter_display_name)
                          : (inv.room_name.empty() ? inv.room_id : inv.room_name);

        // MSC4278: suppress invite avatars when disabled → initials fallback.
        const tk::Image* avatar = nullptr;
        if (owner_.avatar_provider_ && !av_mxc.empty() &&
            tesseract::Settings::instance().invite_avatars)
        {
            avatar = owner_.avatar_provider_(av_mxc);
        }

        draw_avatar(ctx.canvas, avatar, {avatar_cx, avatar_cy}, owner_.avatar_size_(),
                    initials_name, pal.avatar_initials_bg, pal.avatar_initials_text);

        // Text column geometry (no badge reserved).
        float text_x = bounds.x + kRoomListPadX + owner_.avatar_size_() + kRoomListAvatarGap;
        float text_w = bounds.w - (text_x - bounds.x) - kRoomListPadX;
        text_w = std::max<float>(text_w, 0);

        // Primary / secondary text.
        // DM invite:    primary = inviter display name, secondary = @user_id
        // Group invite: primary = room name, secondary = "Invited by <name>"
        const std::string primary =
            inv.is_direct ? (inv.inviter_display_name.empty() ? inv.inviter_user_id
                                                              : inv.inviter_display_name)
                          : (inv.room_name.empty() ? inv.room_id : inv.room_name);

        const std::string secondary =
            inv.is_direct ? inv.inviter_user_id
                          : tk::trf(tk::tr("Invited by {0}"),
                                    {inv.inviter_display_name.empty() ? inv.inviter_user_id
                                                                      : inv.inviter_display_name});

        // Cache keyed on room_id.
        auto& cache = room_cache_[inv.room_id];
        if (cache.display_name != primary || cache.text_w != text_w || cache.preview != secondary)
        {
            cache.display_name = primary;
            cache.text_w = text_w;
            cache.preview = secondary;
            cache.badge_text = {};

            tk::TextStyle name_style{};
            name_style.role = tk::FontRole::Body;
            name_style.trim = tk::TextTrim::Ellipsis;
            name_style.max_width = text_w;
            cache.name_layout = ctx.factory.build_text(primary, name_style);

            tk::TextStyle prev_style{};
            prev_style.role = tk::FontRole::SidebarPreview;
            prev_style.trim = tk::TextTrim::Ellipsis;
            prev_style.max_width = text_w;
            cache.preview_layout = ctx.factory.build_text(secondary, prev_style);

            cache.badge_layout = nullptr;
        }

        if (cache.name_layout)
        {
            const tk::Rect name_band{text_x, bounds.y, text_w,
                                     owner_.compact_ ? bounds.h : bounds.h * 0.5f};
            float name_y = bounds.y + (name_band.h - cache.name_layout->measure().h) * 0.5f;
            tk::ClipScope clip(ctx.canvas, name_band);
            ctx.canvas.draw_text(*cache.name_layout, {text_x, name_y}, pal.text_primary);
        }
        if (cache.preview_layout && !owner_.compact_)
        {
            float prev_y = bounds.y + bounds.h * 0.5f +
                           (bounds.h * 0.5f - cache.preview_layout->measure().h) * 0.5f;
            ctx.canvas.draw_text(*cache.preview_layout, {text_x, prev_y}, pal.text_secondary);
        }
    }

    void paint_knock_row(const tesseract::KnockedRoomInfo& k, tk::PaintCtx& ctx, tk::Rect bounds,
                         bool selected, bool hovered)
    {
        const auto pal = tk::row_palette(ctx.theme, selected);

        // Row background — same treatment as invite/room rows.
        if (selected || hovered)
        {
            const tk::Color fill =
                selected ? ctx.theme.palette.sidebar_selected : ctx.theme.palette.sidebar_hover;
            const tk::Rect highlight{bounds.x + tesseract::visual::kSpaceXS, bounds.y,
                                     bounds.w - 2.0f * tesseract::visual::kSpaceXS, bounds.h};
            ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM, fill);
            if (!selected)
            {
                tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, highlight,
                                           tesseract::visual::kRadiusSM);
            }
            if (selected)
            {
                tk::ClipScope clip(ctx.canvas, highlight, tesseract::visual::kRadiusSM);
                ctx.canvas.fill_rect({highlight.x, highlight.y, kActiveBarW, highlight.h},
                                     pal.accent);
            }
        }

        float avatar_cx = bounds.x + kRoomListPadX + owner_.avatar_size_() * 0.5f;
        float avatar_cy = bounds.y + bounds.h * 0.5f;

        const std::string& initials_name = k.room_name.empty() ? k.room_id : k.room_name;

        const tk::Image* avatar = nullptr;
        if (owner_.avatar_provider_ && !k.room_avatar_url.empty())
        {
            avatar = owner_.avatar_provider_(k.room_avatar_url);
        }

        draw_avatar(ctx.canvas, avatar, {avatar_cx, avatar_cy}, owner_.avatar_size_(),
                    initials_name, pal.avatar_initials_bg, pal.avatar_initials_text);

        float text_x = bounds.x + kRoomListPadX + owner_.avatar_size_() + kRoomListAvatarGap;
        float text_w = bounds.w - (text_x - bounds.x) - kRoomListPadX;
        text_w = std::max<float>(text_w, 0);

        const std::string primary = k.room_name.empty() ? k.room_id : k.room_name;
        const std::string secondary = tk::tr("Request pending");

        // Cache keyed on room_id — shared with paint_room/paint_invite; a
        // room can't be both joined/invited and knocked at once, so ids
        // never collide across those callers.
        auto& cache = room_cache_[k.room_id];
        if (cache.display_name != primary || cache.text_w != text_w || cache.preview != secondary)
        {
            cache.display_name = primary;
            cache.text_w = text_w;
            cache.preview = secondary;
            cache.badge_text = {};

            tk::TextStyle name_style{};
            name_style.role = tk::FontRole::Body;
            name_style.trim = tk::TextTrim::Ellipsis;
            name_style.max_width = text_w;
            cache.name_layout = ctx.factory.build_text(primary, name_style);

            tk::TextStyle prev_style{};
            prev_style.role = tk::FontRole::SidebarPreview;
            prev_style.trim = tk::TextTrim::Ellipsis;
            prev_style.max_width = text_w;
            cache.preview_layout = ctx.factory.build_text(secondary, prev_style);

            cache.badge_layout = nullptr;
        }

        if (cache.name_layout)
        {
            const tk::Rect name_band{text_x, bounds.y, text_w,
                                     owner_.compact_ ? bounds.h : bounds.h * 0.5f};
            float name_y = bounds.y + (name_band.h - cache.name_layout->measure().h) * 0.5f;
            tk::ClipScope clip(ctx.canvas, name_band);
            ctx.canvas.draw_text(*cache.name_layout, {text_x, name_y}, pal.text_primary);
        }
        if (cache.preview_layout && !owner_.compact_)
        {
            float prev_y = bounds.y + bounds.h * 0.5f +
                           (bounds.h * 0.5f - cache.preview_layout->measure().h) * 0.5f;
            ctx.canvas.draw_text(*cache.preview_layout, {text_x, prev_y}, pal.text_secondary);
        }
    }

    void paint_unjoined_room(const tesseract::RoomSummary& s, tk::PaintCtx& ctx, tk::Rect bounds,
                             bool selected, bool hovered)
    {
        const auto pal = tk::row_palette(ctx.theme, selected);

        if (selected || hovered)
        {
            const tk::Rect highlight{bounds.x + tesseract::visual::kSpaceXS, bounds.y,
                                     bounds.w - 2.0f * tesseract::visual::kSpaceXS, bounds.h};
            ctx.canvas.fill_rounded_rect(highlight, tesseract::visual::kRadiusSM,
                                         selected ? pal.sidebar_selected : pal.sidebar_hover);
            if (!selected)
            {
                tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, highlight,
                                           tesseract::visual::kRadiusSM);
            }
            if (selected)
            {
                tk::ClipScope clip(ctx.canvas, highlight, tesseract::visual::kRadiusSM);
                ctx.canvas.fill_rect({highlight.x, highlight.y, kActiveBarW, highlight.h},
                                     pal.accent);
            }
        }

        float avatar_cx = bounds.x + kRoomListPadX + owner_.avatar_size_() * 0.5f;
        float avatar_cy = bounds.y + bounds.h * 0.5f;

        const bool loading = s.name.empty();

        // Per-row lazy fetch: fire once per room_id; host deduplicates in-flight requests.
        if (loading && owner_.on_unjoined_room_summary_needed)
        {
            owner_.on_unjoined_room_summary_needed(s.room_id);
        }

        const tk::Image* avatar = nullptr;
        if (!loading && owner_.avatar_provider_ && !s.avatar_url.empty())
        {
            avatar = owner_.avatar_provider_(s.avatar_url);
            if (!avatar && owner_.on_unjoined_room_avatar_needed)
            {
                owner_.on_unjoined_room_avatar_needed(s);
            }
        }
        // Use room_id for the initials disc even while loading so each row has a
        // distinct placeholder colour.
        const std::string& initials_src = loading ? s.room_id : s.name;
        draw_avatar(ctx.canvas, avatar, {avatar_cx, avatar_cy}, owner_.avatar_size_(), initials_src,
                    pal.avatar_initials_bg, pal.avatar_initials_text);

        float text_x = bounds.x + kRoomListPadX + owner_.avatar_size_() + kRoomListAvatarGap;
        float text_w = bounds.w - (text_x - bounds.x) - kRoomListPadX;
        text_w = std::max<float>(text_w, 0);

        // Name + members/join-rule on two lines, muted to signal unjoined.
        const std::uint8_t kAlpha =
            ctx.theme.high_contrast ? 255 : 153; // ~60%; no dimming in High Contrast

        const std::string display = loading ? tk::tr("Loading\xe2\x80\xa6") : s.name;
        std::string meta;
        if (loading)
        {
            meta = tk::tr("Fetching room details\xe2\x80\xa6");
        }
        else
        {
            meta = tk::trf(
                tk::trn("{0} member", "{0} members", static_cast<long>(s.num_joined_members)),
                {std::to_string(s.num_joined_members)});
            if (s.join_rule == "knock")
            {
                meta += " \xc2\xb7 " + tk::tr("Knock");
            }
            else if (s.join_rule == "invite")
            {
                meta += " \xc2\xb7 " + tk::tr("Invite-only");
            }
            else if (s.join_rule == "restricted")
            {
                meta += " \xc2\xb7 " + tk::tr("Restricted");
            }
        }

        auto& cache = room_cache_[s.room_id];
        if (cache.display_name != display || cache.text_w != text_w || cache.preview != meta)
        {
            cache.display_name = display;
            cache.text_w = text_w;
            cache.preview = meta;
            cache.badge_layout = nullptr;

            tk::TextStyle name_style{};
            name_style.role = tk::FontRole::Body;
            name_style.trim = tk::TextTrim::Ellipsis;
            name_style.max_width = text_w;
            cache.name_layout = ctx.factory.build_text(display, name_style);

            tk::TextStyle prev_style{};
            prev_style.role = tk::FontRole::SidebarPreview;
            prev_style.trim = tk::TextTrim::Ellipsis;
            prev_style.max_width = text_w;
            cache.preview_layout = ctx.factory.build_text(meta, prev_style);
        }

        if (cache.name_layout)
        {
            const tk::Rect name_band{text_x, bounds.y, text_w,
                                     owner_.compact_ ? bounds.h : bounds.h * 0.5f};
            float name_y = bounds.y + (name_band.h - cache.name_layout->measure().h) * 0.5f;
            tk::ClipScope clip(ctx.canvas, name_band);
            ctx.canvas.draw_text(*cache.name_layout, {text_x, name_y},
                                 pal.text_primary.with_alpha(kAlpha));
        }
        if (cache.preview_layout && !owner_.compact_)
        {
            float prev_y = bounds.y + bounds.h * 0.5f +
                           (bounds.h * 0.5f - cache.preview_layout->measure().h) * 0.5f;
            ctx.canvas.draw_text(*cache.preview_layout, {text_x, prev_y},
                                 pal.text_secondary.with_alpha(kAlpha));
        }
    }

    RoomListView& owner_;

    // When the factory pointer changes (DPI migration to a new screen) all
    // cached TextLayout objects are invalid and must be rebuilt.
    tk::CanvasFactory* factory_seen_ = nullptr;

    // A stable, content-independent reference layout (plain FontRole::
    // SidebarPreview, no emoji) whose ascent/height anchor the preview
    // baseline in paint_row — see the comment at its use site.
    std::unique_ptr<tk::TextLayout> preview_metrics_layout_;

    std::unordered_map<std::string, RoomRowCache> room_cache_;
    HeaderRowCache header_cache_[RoomListView::kNumSections] = {};
};

// ─────────────────────────────────────────────────────────────────────────

RoomListView::~RoomListView() = default;

RoomListView::RoomListView() : adapter_(std::make_unique<Adapter>(*this))
{
    collapsed_[kSecInactive] = true; // Inactive starts collapsed to declutter.

    auto list = tk::create_widget<tk::ListView>(this);
    list->set_adapter(adapter_.get());
    // Mouse-driven only: row selection/collapse-toggle below is wired via
    // on_row_clicked (fired from on_pointer_up, independent of focusable()),
    // not Tab/arrow-key navigation. Leaving this list Tab-focusable would
    // make Host::dispatch_pointer_down's click-focus logic move keyboard
    // focus onto the room list itself on an ordinary click (even a
    // re-click of the already-active room, or a section-header click),
    // stealing focus from the compose box for no reason.
    // Stays focusable() (Tab/arrow-key row navigation is a real,
    // intentional keyboard feature) but opts out of the click-focus grab:
    // row selection/collapse-toggle below is wired via on_row_clicked
    // (fired from on_pointer_up, independent of focus_on_click()), so an
    // ordinary mouse click already performs a complete action on its own
    // and shouldn't also steal keyboard focus from the compose box (e.g.
    // re-clicking the already-active room, or clicking a section header).
    list->set_focus_on_click(false);
    list->on_row_clicked = [this](int idx)
    {
        if (idx < 0)
        {
            return;
        }
        activate_row_(static_cast<std::size_t>(idx));
    };
    list->on_scroll = [this]
    {
        if (on_scroll)
        {
            on_scroll();
        }
    };
    list_ = add_child(std::move(list));

    // Header buttons. They must not take keyboard focus on click: "×" would
    // pull focus out of the search field it just cleared.
    {
        auto join = tk::create_widget<tk::Button>(this, "", std::function<void()>{},
                                                  tk::Button::Variant::Icon);
        join->set_icon(kJoinSvg, 18.0f);
        join->set_accessible_name(tk::tr("Join a Room"));
        join->set_focus_on_click(false);
        join->set_on_click(
            [this]
            {
                if (on_add_room_requested)
                {
                    on_add_room_requested();
                }
            });
        join_btn_ = add_child(std::move(join));
        join_btn_->set_visible(false);

        auto clear = tk::create_widget<tk::Button>(this, "", std::function<void()>{},
                                                   tk::Button::Variant::Icon);
        clear->set_icon(kCloseSvg, 14.0f);
        clear->set_accessible_name(tk::tr("Clear"));
        clear->set_focus_on_click(false);
        clear->set_on_click(
            [this]
            {
                if (on_search_clear)
                {
                    on_search_clear();
                }
            });
        clear_btn_ = add_child(std::move(clear));
        clear_btn_->set_visible(false);
    }

    if (host())
    {
        auto search = tk::create_widget<tk::TextField>(this, kSearchBarH - 2.0f * kSearchBarInsetY);
        search->set_placeholder(tk::tr("Search rooms\xe2\x80\xa6"));
        search_field_ = add_child(std::move(search));
    }

    // Room row context menu — renders in its own native popup surface (see
    // PopupMenu's own doc comment), so it's never painted/hit-tested as part
    // of this view's own tree.
    auto ctx_menu = std::make_unique<PopupMenu>();
    room_context_menu_ = add_child(std::move(ctx_menu));
    room_context_menu_->on_dismissed = [this]
    {
        room_context_menu_->close();
    };
    room_context_menu_->on_layout_changed = [this]
    {
        if (auto* h = host())
        {
            h->request_relayout();
            h->request_repaint();
        }
    };
}

void RoomListView::set_rooms(std::vector<tesseract::RoomInfo> rooms)
{
    // push_rooms_ calls this on essentially every sync tick that touches any
    // room, not just switch-relevant ones — skip the full item rebuild +
    // ListView remeasure when nothing this view actually renders changed.
    if (rooms == rooms_)
    {
        return;
    }
    // Forget the hover fade of rooms that left the list.
    if (adapter_)
    {
        adapter_->prune_hover_fade(rooms);
    }
    // heights_dirty_ is true until the first paint pass, so visible_range()
    // returns {0,-1} and visible_room_ids() returns {} on the very first call.
    // Track the empty→non-empty transition separately so the initial load
    // always fires on_scroll() and triggers the first backfill pass.
    bool first_load = rooms_.empty() && !rooms.empty();
    auto prev_visible = visible_room_ids();
    rooms_ = std::move(rooms);
    rebuild_items();
    // Sample BEFORE invalidate_data(): that call sets heights_dirty_, which
    // makes visible_range() return {0,-1} and visible_room_ids() return {}.
    // Capturing here means we read the rebuilt items_ with the pre-rebuild
    // row offsets (still valid since heights haven't been remeasured yet),
    // giving a correct comparison even when rows are uniform height.
    bool layout_changed = on_scroll && (first_load || visible_room_ids() != prev_visible);
    if (list_)
    {
        list_->invalidate_data();
    }
    set_selected_room(selected_room_id_cache_);
    // After the section buckets are rebuilt: bring the most-recent unread room
    // into view if new activity arrived (and the user enabled the behavior).
    autoscroll_to_unread_();
    if (layout_changed)
    {
        on_scroll();
    }
}

void RoomListView::set_invites(const std::vector<tesseract::InviteInfo>* invites)
{
    invites_ = invites;
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
    set_selected_room(selected_room_id_cache_);
}

void RoomListView::set_my_knocks(const std::vector<tesseract::KnockedRoomInfo>* knocks)
{
    my_knocks_ = knocks;
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
    set_selected_room(selected_room_id_cache_);
}

void RoomListView::set_space_unjoined_rooms(std::vector<tesseract::RoomSummary> rooms)
{
    space_unjoined_rooms_ = std::move(rooms);
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
}

void RoomListView::clear_space_unjoined_rooms()
{
    space_unjoined_rooms_.clear();
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
}

void RoomListView::update_unjoined_room_summary(const tesseract::RoomSummary& s)
{
    for (auto& entry : space_unjoined_rooms_)
    {
        if (entry.room_id == s.room_id)
        {
            entry = s;
            break;
        }
    }
    if (list_)
    {
        list_->invalidate_data();
    }
}

int RoomListView::unjoined_room_count() const
{
    return static_cast<int>(space_unjoined_rooms_.size());
}

bool RoomListView::unjoined_rows_visible() const
{
    return std::ranges::any_of(items_,
                               [](const Item& it)
                               {
                                   return it.kind == Item::Kind::SpaceUnjoined;
                               });
}

void RoomListView::refresh()
{
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
    set_selected_room(selected_room_id_cache_);
}

float RoomListView::longest_visible_row_width(tk::CanvasFactory& factory, const tk::Theme& theme)
{
    // Only the room rows currently on screen are measured — a full pass over
    // every room in a large account froze the UI on startup. The result is
    // memoised per (item rebuild, visible range, canvas factory); scrolling a
    // longer row into view refreshes it on the next layout.
    int first = 0, last = -1;
    if (list_)
    {
        auto vr = list_->visible_range();
        first = vr.first;
        last = vr.second;
    }
    if (longest_row_w_cache_ >= 0.0f && longest_row_cache_epoch_ == layout_epoch_ &&
        longest_row_cache_factory_ == &factory && longest_row_cache_first_ == first &&
        longest_row_cache_last_ == last)
    {
        return longest_row_w_cache_;
    }

    float widest = 0.0f;
    for (int i = first; i <= last && static_cast<std::size_t>(i) < items_.size(); ++i)
    {
        const auto& item = items_[static_cast<std::size_t>(i)];
        if (item.kind != Item::Kind::Room)
        {
            continue;
        }
        const auto& rooms = section_rooms_[item.section];
        if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
        {
            continue;
        }
        widest = std::max(widest,
                          adapter_->room_row_content_width(factory, theme, *rooms[item.room_idx]));
    }

    longest_row_w_cache_ = widest;
    longest_row_cache_epoch_ = layout_epoch_;
    longest_row_cache_factory_ = &factory;
    longest_row_cache_first_ = first;
    longest_row_cache_last_ = last;
    return widest;
}

void RoomListView::set_compact(bool on)
{
    if (compact_ == on)
    {
        return;
    }
    compact_ = on;
    if (adapter_)
    {
        adapter_->clear_row_caches();
    }
    ++layout_epoch_;
    if (list_)
    {
        list_->invalidate_data();
    }
    if (auto* h = host())
    {
        h->request_relayout();
        h->request_repaint();
    }
}

float RoomListView::avatar_size_() const
{
    if (!compact_)
    {
        return kRoomListAvatarSize;
    }
    // A little bigger than the name's glyph height so the avatar reads as
    // inline with the text.
    return std::round(21.0f * tk::font_height_scale(tk::FontRole::SidebarName));
}

float RoomListView::row_h_() const
{
    if (compact_)
    {
        return avatar_size_() + kRoomListPadY * 2.0f;
    }
    // Two text lines (name + preview) beside the avatar: grow with the larger.
    const float scale = std::max(tk::font_height_scale(tk::FontRole::SidebarName),
                                 tk::font_height_scale(tk::FontRole::SidebarPreview));
    return std::ceil(kRoomListRowH * scale);
}

float RoomListView::thumb_() const
{
    return row_h_() - kRoomListPadY * 2.0f;
}

void RoomListView::set_icon_only(bool on)
{
    if (icon_only_ == on)
    {
        return;
    }
    icon_only_ = on;
    // There is no search field to show or clear a filter in.
    if (on && !search_text_.empty())
    {
        search_text_.clear();
        if (search_field_)
        {
            search_field_->set_text("");
        }
    }
    if (!on)
    {
        icon_only_hover_room_.clear();
    }
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
    set_selected_room(selected_room_id_cache_);
    if (auto* h = host())
    {
        h->request_relayout();
        h->request_repaint();
    }
}

void RoomListView::paint_overlay(tk::PaintCtx& ctx)
{
    tk::Widget::paint_overlay(ctx);

    if (!icon_only_ || icon_only_hover_room_.empty() || !adapter_ || !list_)
    {
        return;
    }

    const int idx = item_index_for_room_(icon_only_hover_room_);
    if (idx < 0)
    {
        return;
    }
    const tk::Rect row = list_->row_world_rect(idx);
    if (row.empty())
    {
        return;
    }

    // Resolve the RoomInfo* for the hovered id.
    const tesseract::RoomInfo* room = nullptr;
    if (static_cast<std::size_t>(idx) < items_.size())
    {
        const auto& item = items_[static_cast<std::size_t>(idx)];
        if (item.kind == Item::Kind::Room)
        {
            const auto& rooms = section_rooms_[item.section];
            if (item.room_idx >= 0 && std::cmp_less(item.room_idx, rooms.size()))
            {
                room = rooms[item.room_idx];
            }
        }
    }
    if (!room)
    {
        return;
    }

    // Flyout panel: starts at the sidebar's left edge and extends rightward
    // over the chat pane, sized to the room's full row content (bounded so a
    // pathological name can't run off a reasonable window).
    constexpr float kFlyoutMaxW = 460.0f;
    const float w =
        std::min(kFlyoutMaxW, adapter_->room_row_content_width(ctx.factory, ctx.theme, *room));
    const tk::Rect panel{bounds_.x, row.y, w, row.h};

    const auto& pal = ctx.theme.palette;
    // Faux elevation: a translucent dark halo behind the panel, then the
    // panel fill and a hairline border.
    ctx.canvas.fill_rounded_rect({panel.x - 1.0f, panel.y - 1.0f, panel.w + 3.0f, panel.h + 3.0f},
                                 tesseract::visual::kRadiusSM + 1.0f, tk::Color{0, 0, 0, 48});
    ctx.canvas.fill_rounded_rect(panel, tesseract::visual::kRadiusSM, pal.sidebar_bg);
    ctx.canvas.stroke_rounded_rect(panel, tesseract::visual::kRadiusSM, pal.separator, 1.0f);

    const tk::Rect row_bounds{panel.x + kRoomRowOuterPadX, panel.y,
                              panel.w - 2.0f * kRoomRowOuterPadX, panel.h};
    adapter_->paint_room_row_expanded(*room, ctx, row_bounds, room->id == selected_room_id_cache_);
}

void RoomListView::set_section_collapsed(int section, bool collapsed)
{
    if (section < 0 || section >= kNumSections)
    {
        return;
    }
    if (collapsed_[section] == collapsed)
    {
        return;
    }
    collapsed_[section] = collapsed;
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
    // The selected room is on another row now.
    set_selected_room(selected_room_id_cache_);
    if (on_scroll)
    {
        on_scroll();
    }
}

float RoomListView::scroll_fraction() const
{
    return list_ ? list_->scroll_fraction() : 0.f;
}

void RoomListView::scroll_to_offset(float t)
{
    if (list_)
    {
        list_->scroll_to_offset(t);
    }
}

std::array<bool, RoomListView::kNumSections> RoomListView::collapsed_state() const
{
    std::array<bool, kNumSections> s{};
    std::copy(collapsed_, collapsed_ + kNumSections, s.begin());
    return s;
}

void RoomListView::set_avatar_provider(AvatarProvider p)
{
    avatar_provider_ = std::move(p);
}

void RoomListView::set_sticker_provider(StickerProvider p)
{
    sticker_provider_ = std::move(p);
}

void RoomListView::set_presence_provider(PresenceProvider p)
{
    presence_provider_ = std::move(p);
}

void RoomListView::set_media_allowed_provider(MediaAllowedProvider p)
{
    media_allowed_provider_ = std::move(p);
}

void RoomListView::set_room_open_in_tab_provider(RoomOpenInTabProvider p)
{
    room_open_in_tab_provider_ = std::move(p);
}

void RoomListView::set_room_open_in_window_provider(RoomOpenInWindowProvider p)
{
    room_open_in_window_provider_ = std::move(p);
}

int RoomListView::item_index_for_room_(const std::string& id) const
{
    if (id.empty())
    {
        return -1;
    }
    for (int i = 0; std::cmp_less(i, items_.size()); ++i)
    {
        const auto& item = items_[static_cast<std::size_t>(i)];
        if (item.kind != Item::Kind::Room)
        {
            continue;
        }
        const auto& rooms = section_rooms_[item.section];
        if (item.room_idx >= 0 && std::cmp_less(item.room_idx, rooms.size()) &&
            rooms[item.room_idx]->id == id)
        {
            return i;
        }
    }
    return -1;
}

void RoomListView::set_selected_room(const std::string& room_id)
{
    const bool refresh = room_id == selected_room_id_cache_;
    selected_room_id_cache_ = room_id;
    // A room-list update re-applies the open room: leave the user's cursor.
    if (!list_ || (refresh && list_->has_keyboard_cursor()))
    {
        return;
    }
    list_->set_selected_index(item_index_for_room_(room_id));
}

const tesseract::RoomInfo* RoomListView::most_recent_unread_active_() const
{
    const tesseract::RoomInfo* best = nullptr;
    // Favorites/DMs/Rooms first, Spaces last: on equal timestamps a concrete
    // unread room is preferred over the space that aggregates it.
    for (int sec : {kSecUnread, kSecFavorites, kSecDMs, kSecRooms, kSecSpaces})
    {
        for (const auto* r : section_rooms_[sec])
        {
            if (r->notification_count == 0 || r->is_low_priority)
            {
                continue;
            }
            if (!best || r->last_activity_ts > best->last_activity_ts)
            {
                best = r;
            }
        }
    }
    return best;
}

void RoomListView::autoscroll_to_unread_()
{
    if (!list_ || !tesseract::Settings::instance().autoscroll_unread_rooms)
    {
        return;
    }
    const tesseract::RoomInfo* target = most_recent_unread_active_();
    if (!target || target->last_activity_ts <= last_unread_scroll_ts_)
    {
        return;
    }
    last_unread_scroll_ts_ = target->last_activity_ts;
    int idx = item_index_for_room_(target->id);
    if (idx >= 0)
    {
        // Deferred: set_rooms just marked heights dirty, so row offsets aren't
        // valid until the next arrange()/paint pass.
        list_->scroll_to_index_deferred(idx, /*align_top=*/false);
    }
}

std::string RoomListView::selected_room_id() const
{
    if (!list_)
    {
        return {};
    }
    int flat = list_->selected_index();
    if (flat >= 0 && std::cmp_less(flat, items_.size()))
    {
        const auto& item = items_[static_cast<std::size_t>(flat)];
        if (item.kind == Item::Kind::Room)
        {
            const auto& rooms = section_rooms_[item.section];
            if (item.room_idx >= 0 && std::cmp_less(item.room_idx, rooms.size()))
            {
                return rooms[item.room_idx]->id;
            }
        }
    }
    return selected_room_id_cache_;
}

int RoomListView::selected_index() const
{
    if (!list_)
    {
        return -1;
    }
    int flat = list_->selected_index();
    if (flat < 0 || std::cmp_greater_equal(flat, items_.size()))
    {
        return -1;
    }
    if (items_[static_cast<std::size_t>(flat)].kind == Item::Kind::Header ||
        items_[static_cast<std::size_t>(flat)].kind == Item::Kind::Invite ||
        items_[static_cast<std::size_t>(flat)].kind == Item::Kind::Knock)
    {
        return -1;
    }
    // Count visible room items before this flat index (headers excluded).
    int room_idx = 0;
    for (int i = 0; i < flat; ++i)
    {
        if (items_[static_cast<std::size_t>(i)].kind == Item::Kind::Room)
        {
            ++room_idx;
        }
    }
    return room_idx;
}

void RoomListView::on_fonts_changed()
{
    // Row heights, cached row layouts and the widest-row memo all depend on
    // the fonts.
    if (adapter_)
    {
        adapter_->clear_row_caches();
    }
    ++layout_epoch_;
    if (list_)
    {
        list_->invalidate_data();
    }
    tk::Widget::on_fonts_changed();
}

void RoomListView::on_theme_changed(const tk::Theme& t)
{
    if (search_field_)
    {
        search_field_->set_text_color(t.palette.text_primary);
        // Match the rounded card fill painted behind it in
        // paint_before_children() — otherwise the native control's own
        // offscreen capture falls back to the nearest ancestor background
        // (RootWidget's theme.palette.bg), which is a different color than
        // the card it sits on.
        search_field_->set_background_color(t.palette.compose_card_bg);
    }
}

void RoomListView::set_search_text(std::string q)
{
    if (q == search_text_)
    {
        return;
    }
    search_text_ = std::move(q);
    rebuild_items();
    if (list_)
    {
        list_->invalidate_data();
    }
    set_selected_room(selected_room_id_cache_);
}

std::vector<std::string> RoomListView::visible_room_ids() const
{
    if (!list_)
    {
        return {};
    }
    auto [first, last] = list_->visible_range();
    if (last < first)
    {
        return {};
    }
    std::vector<std::string> ids;
    for (int i = first; i <= last && static_cast<std::size_t>(i) < items_.size(); ++i)
    {
        const auto& item = items_[static_cast<std::size_t>(i)];
        if (item.kind == Item::Kind::Room)
        {
            const auto& rooms = section_rooms_[item.section];
            if (item.room_idx >= 0 && std::cmp_less(item.room_idx, rooms.size()))
            {
                ids.push_back(rooms[item.room_idx]->id);
            }
        }
    }
    return ids;
}

std::vector<tk::MediaPrefetchKey> RoomListView::collect_prefetchable_media_keys() const
{
    std::vector<tk::MediaPrefetchKey> keys;
    if (!list_)
    {
        return keys;
    }
    auto [first, last] = list_->visible_range();
    if (last < first)
    {
        return keys;
    }
    for (int i = first; i <= last && static_cast<std::size_t>(i) < items_.size(); ++i)
    {
        const auto& item = items_[static_cast<std::size_t>(i)];
        if (item.kind != Item::Kind::Room)
        {
            continue;
        }
        const auto& rooms = section_rooms_[item.section];
        if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
        {
            continue;
        }
        const auto& room = *rooms[item.room_idx];
        // Mirrors Adapter::paint_room's avatar lookup (see its use of
        // owner_.avatar_provider_ above) — applies to every room row
        // (space or not), unlike the last-message thumbnail below.
        if (const std::string& av_mxc = room.effective_avatar_url(); !av_mxc.empty())
        {
            keys.push_back({tk::CacheKey::thumbnail(av_mxc, tesseract::visual::kAvatarCacheSize,
                                                    tesseract::visual::kAvatarCacheSize),
                            tk::MediaKind::RoomAvatar});
        }
        // Mirrors Adapter::paint_room's thumbnail-lookup (see its use of
        // owner_.sticker_provider_ above).
        if (room.is_space || room.last_message_kind.empty())
        {
            continue;
        }
        const std::string& kind = room.last_message_kind;
        std::string thumb_url =
            kind == "sticker" ? room.last_message_sticker_url
                              : (kind == "image" ? room.last_message_thumbnail_url : std::string{});
        if (!thumb_url.empty())
        {
            keys.push_back({tk::CacheKey::media(std::move(thumb_url)), tk::MediaKind::MediaImage});
        }
    }
    return keys;
}

void RoomListView::rebuild_items()
{
    // 1. Clear buckets.
    for (auto& sr : section_rooms_)
    {
        sr.clear();
    }

    // 2. Classify each room into a section, applying the search filter.
    const auto& settings = tesseract::Settings::instance();
    const bool group_unread = settings.group_unread_rooms;
    const bool group_inactive = settings.group_inactive_rooms;
    const int threshold_days = settings.inactive_room_threshold_days;
    const std::uint64_t now_ms =
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count());

    for (const auto& r : rooms_)
    {
        // An upgraded (tombstoned) room is a dead end once its successor is
        // joined; until then it stays listed (its banner offers "Join the new
        // room"). Keep the open one so the selection doesn't vanish under it.
        if (!r.successor_room_id.empty() && r.successor_joined && r.id != selected_room_id_cache_)
        {
            continue;
        }
        const std::string& hay = r.name.empty() ? r.id : r.name;
        if (!search_text_.empty() && !name_matches(hay, search_text_))
        {
            continue;
        }

        int sec = classify_room_section(r, group_unread, group_inactive, threshold_days, now_ms);
        section_rooms_[sec].push_back(&r);
    }

    // 3. Build flat item list.
    items_.clear();

    // Invitations section — always comes first, never collapsed, no search
    // filter (invites are few and always shown in full).
    if (invites_ && !invites_->empty())
    {
        items_.push_back({Item::Kind::Header, kSecInvites, 0});
        for (int i = 0; std::cmp_less(i, invites_->size()); ++i)
        {
            items_.push_back({Item::Kind::Invite, kSecInvites, i});
        }
    }

    // Requests to Join (MSC2403) — right after Invitations so a user's
    // pending knock is just as hard to miss as an invite; the numeric value
    // of kSecKnocks (deliberately kept high, alongside kSecSpaceUnjoined) is
    // unrelated to on-screen position, which is purely insertion order here.
    // Always shown in full, no search filter (the pending-knock set is
    // always small), and — like Invitations — collapsed_[kSecKnocks] toggles
    // the header's own chevron but doesn't hide these rows.
    if (my_knocks_ && !my_knocks_->empty())
    {
        items_.push_back({Item::Kind::Header, kSecKnocks, 0});
        for (int i = 0; std::cmp_less(i, my_knocks_->size()); ++i)
        {
            items_.push_back({Item::Kind::Knock, kSecKnocks, i});
        }
    }

    // Emit kSecUnread between Invitations and Favorites.
    if (!section_rooms_[kSecUnread].empty())
    {
        items_.push_back({Item::Kind::Header, kSecUnread, 0});
        if (collapsed_[kSecUnread] && search_text_.empty())
        {
            for (int i = 0; std::cmp_less(i, section_rooms_[kSecUnread].size()); ++i)
            {
                const auto* r = section_rooms_[kSecUnread][i];
                if (r->notification_count > 0 || r->highlight_count > 0 ||
                    r->id == selected_room_id_cache_)
                {
                    items_.push_back({Item::Kind::Room, kSecUnread, i});
                }
            }
        }
        else
        {
            for (int i = 0; std::cmp_less(i, section_rooms_[kSecUnread].size()); ++i)
            {
                items_.push_back({Item::Kind::Room, kSecUnread, i});
            }
        }
    }

    // Room sections — kSecInvites and kSecSpaceUnjoined slots are skipped
    // (they use separate data sources; kSecSpaceUnjoined is appended below).
    for (int s = kSecFavorites; s < kNumSections; ++s)
    {
        if (s == kSecSpaceUnjoined || s == kSecUnread || s == kSecKnocks)
        {
            continue; // handled separately above/below
        }
        if (section_rooms_[s].empty())
        {
            continue;
        }
        items_.push_back({Item::Kind::Header, s, 0});
        if (collapsed_[s] && search_text_.empty())
        {
            for (int r = 0; std::cmp_less(r, section_rooms_[s].size()); ++r)
            {
                if (section_rooms_[s][r]->notification_count > 0 ||
                    section_rooms_[s][r]->highlight_count > 0 ||
                    section_rooms_[s][r]->id == selected_room_id_cache_)
                {
                    items_.push_back({Item::Kind::Room, s, r});
                }
            }
            continue;
        }
        for (int r = 0; std::cmp_less(r, section_rooms_[s].size()); ++r)
        {
            items_.push_back({Item::Kind::Room, s, r});
        }
    }

    // "Available to Join" — driven by space_unjoined_rooms_, not section_rooms_.
    // Only shown when the caller has populated it (i.e. drilled into a space).
    // The search filter applies here too; items index the unfiltered vector.
    std::vector<int> unjoined_matches;
    for (int i = 0; std::cmp_less(i, space_unjoined_rooms_.size()); ++i)
    {
        const auto& u = space_unjoined_rooms_[static_cast<std::size_t>(i)];
        if (search_text_.empty() || name_matches(u.name.empty() ? u.room_id : u.name, search_text_))
        {
            unjoined_matches.push_back(i);
        }
    }
    if (!unjoined_matches.empty())
    {
        items_.push_back({Item::Kind::Header, kSecSpaceUnjoined, 0});
        if (!collapsed_[kSecSpaceUnjoined] || !search_text_.empty())
        {
            for (const int i : unjoined_matches)
            {
                items_.push_back({Item::Kind::SpaceUnjoined, kSecSpaceUnjoined, i});
            }
        }
    }

    // Icon-only sidebar: no section headers, no search, and only joined-room
    // rows (invites / knocks / unjoined-space rows need their full-width
    // painters, so they're simply hidden until the sidebar is expanded again).
    if (icon_only_)
    {
        std::erase_if(items_,
                      [](const Item& it)
                      {
                          return it.kind != Item::Kind::Room;
                      });
    }

    // Invalidate longest_visible_row_width()'s memo — the set of rows or the
    // expanded sections may have changed.
    ++layout_epoch_;
}

float RoomListView::search_header_h() const
{
    return search_field_visible_ ? kSearchBarH : 0.0f;
}

tk::Size RoomListView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void RoomListView::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;
    if (!list_)
    {
        return;
    }

    // Icon-only mode hides the search field, the + button and the × button.
    bool wants_search = !icon_only_ && !search_hidden_;
    search_field_visible_ = wants_search;

    if (wants_search)
    {
        const float btn_side = kSearchBarH - 2.0f * kSearchBarInsetY;

        // "+" join-room button always anchored to the far right.
        join_room_rect_ = {
            bounds.x + bounds.w - kSearchBarInsetX - btn_side,
            bounds.y + kSearchBarInsetY,
            btn_side,
            btn_side,
        };

        search_field_rect_ = {
            bounds.x + kSearchBarInsetX,
            bounds.y + kSearchBarInsetY,
            std::max(0.0f, join_room_rect_.x - kSearchBarInsetX - (bounds.x + kSearchBarInsetX)),
            std::max(0.0f, kSearchBarH - 2 * kSearchBarInsetY),
        };

        // Clear (×) button: shown to the left of "+" when the search query is
        // non-empty.  Shrink the text field rect further to leave room for it.
        if (!search_text_.empty())
        {
            const float btn_x = join_room_rect_.x - kSearchBarInsetX - btn_side;
            search_clear_rect_ = {
                btn_x,
                bounds.y + kSearchBarInsetY,
                btn_side,
                btn_side,
            };
            search_field_rect_.w = std::max(0.0f, btn_x - kSearchBarInsetX - search_field_rect_.x);
        }
        else
        {
            search_clear_rect_ = {};
        }

        if (search_field_)
        {
            search_field_->set_visible(true);
            search_field_->arrange(ctx, search_field_rect_);
        }
        join_btn_->set_visible(true);
        join_btn_->arrange(ctx, join_room_rect_);
        clear_btn_->set_visible(!search_clear_rect_.empty());
        clear_btn_->arrange(ctx, search_clear_rect_);

        tk::Rect list_bounds{
            bounds.x,
            bounds.y + kSearchBarH,
            bounds.w,
            std::max(0.0f, bounds.h - kSearchBarH),
        };
        list_->arrange(ctx, list_bounds);
    }
    else
    {
        if (search_field_)
        {
            search_field_->set_visible(false);
        }
        search_field_rect_ = {};
        search_clear_rect_ = {};
        join_room_rect_ = {};
        join_btn_->set_visible(false);
        clear_btn_->set_visible(false);
        // Icon-only mode: the list fills the whole strip (no search header).
        list_->arrange(ctx, bounds);
    }

    // The bounds passed here are ignored — PopupMenu renders in its own
    // native popup surface, positioned against its anchor + the screen, not
    // this view's local bounds (see PopupMenu's own doc comment).
    if (room_context_menu_)
    {
        room_context_menu_->arrange(ctx, bounds_);
    }
}

void RoomListView::toggle_section_collapsed_(int section)
{
    if (section < 0 || section >= kNumSections || !list_)
    {
        return;
    }
    collapsed_[section] = !collapsed_[section];
    if (on_section_toggled)
    {
        on_section_toggled(section, collapsed_[section]);
    }
    rebuild_items();
    list_->invalidate_data();
    // Re-apply selection — the selected room may have just been hidden or
    // revealed by the toggle.
    set_selected_room(selected_room_id_cache_);
    if (on_scroll)
    {
        on_scroll();
    }
}

void RoomListView::activate_row_(std::size_t idx)
{
    if (idx >= items_.size())
    {
        return;
    }
    const auto& item = items_[idx];

    if (item.kind == Item::Kind::Header)
    {
        toggle_section_collapsed_(item.section);
        return;
    }

    if (item.kind == Item::Kind::Invite)
    {
        if (!invites_ || item.room_idx < 0 ||
            std::cmp_greater_equal(item.room_idx, invites_->size()))
        {
            return;
        }
        const std::string& rid = (*invites_)[static_cast<std::size_t>(item.room_idx)].room_id;
        if (on_invite_selected)
        {
            on_invite_selected(rid);
        }
        return;
    }

    if (item.kind == Item::Kind::SpaceUnjoined)
    {
        if (item.room_idx < 0 ||
            std::cmp_greater_equal(item.room_idx, space_unjoined_rooms_.size()))
        {
            return;
        }
        if (on_unjoined_room_selected)
        {
            on_unjoined_room_selected(
                space_unjoined_rooms_[static_cast<std::size_t>(item.room_idx)]);
        }
        return;
    }

    if (item.kind == Item::Kind::Knock)
    {
        if (!my_knocks_ || item.room_idx < 0 ||
            std::cmp_greater_equal(item.room_idx, my_knocks_->size()))
        {
            return;
        }
        const std::string& rid = (*my_knocks_)[static_cast<std::size_t>(item.room_idx)].room_id;
        if (on_knock_row_selected)
        {
            on_knock_row_selected(rid);
        }
        return;
    }

    const auto& rooms = section_rooms_[item.section];
    if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
    {
        return;
    }
    selected_room_id_cache_ = rooms[item.room_idx]->id;
    if (on_room_selected)
    {
        on_room_selected(rooms[item.room_idx]->id);
    }
}

RoomListView::StickyHeader RoomListView::sticky_header_() const
{
    StickyHeader s;
    if (!list_ || items_.empty())
    {
        return s;
    }
    auto [first, last] = list_->visible_range();
    (void)last;
    if (first < 0 || static_cast<std::size_t>(first) >= items_.size())
    {
        return s;
    }

    // Find the header item for the section whose rows sit at the viewport top.
    const int section = items_[static_cast<std::size_t>(first)].section;
    int hdr = -1;
    if (items_[static_cast<std::size_t>(first)].kind == Item::Kind::Header)
    {
        hdr = first;
    }
    else
    {
        for (int i = first; i >= 0; --i)
        {
            const auto& it = items_[static_cast<std::size_t>(i)];
            if (it.kind == Item::Kind::Header && it.section == section)
            {
                hdr = i;
                break;
            }
        }
    }
    if (hdr < 0)
    {
        return s;
    }

    const float list_top = bounds_.y + search_header_h();

    // If the real header is at or below the viewport top it renders normally —
    // no overlay needed (and drawing one would double up).
    if (list_->row_world_rect(hdr).y >= list_top)
    {
        return s;
    }

    float world_y = list_top;
    // The next section's header pushes the pinned header up as it approaches.
    for (int i = hdr + 1; std::cmp_less(i, items_.size()); ++i)
    {
        if (items_[static_cast<std::size_t>(i)].kind == Item::Kind::Header)
        {
            const float next_y = list_->row_world_rect(i).y;
            if (next_y < list_top + room_list_header_h())
            {
                world_y = next_y - room_list_header_h();
            }
            break;
        }
    }

    s.show = true;
    s.header_item = hdr;
    s.section = section;
    s.world_y = world_y;
    return s;
}

bool RoomListView::sticky_band_contains_(const StickyHeader& s, tk::Point world) const
{
    if (!s.show)
    {
        return false;
    }
    const float list_top = bounds_.y + search_header_h();
    return world.x >= bounds_.x && world.x < bounds_.x + bounds_.w && world.y >= list_top &&
           world.y < s.world_y + room_list_header_h();
}

tk::Widget* RoomListView::dispatch_pointer_down(tk::Point world)
{
    // The pinned header must win over the rows the inner ListView would
    // otherwise claim first (children are tried before this widget).
    if (visible() && contains_world(world))
    {
        StickyHeader s = sticky_header_();
        if (sticky_band_contains_(s, world))
        {
            press_sticky_section_ = s.section;
            return this;
        }
    }
    return tk::Widget::dispatch_pointer_down(world);
}

tk::Widget* RoomListView::dispatch_pointer_move(tk::Point world, bool* dirty)
{
    if (visible() && contains_world(world))
    {
        StickyHeader s = sticky_header_();
        if (sticky_band_contains_(s, world))
        {
            if (!sticky_hovered_)
            {
                sticky_hovered_ = true;
                if (dirty)
                {
                    *dirty = true;
                }
            }
            // Clear any row hover beneath the pinned header so two rows don't
            // appear highlighted at once.
            if (list_)
            {
                list_->on_pointer_leave();
            }
            return this;
        }
    }
    if (sticky_hovered_)
    {
        sticky_hovered_ = false;
        if (dirty)
        {
            *dirty = true;
        }
    }

    // Icon-only mode: track which room the pointer is over so paint_overlay()
    // can draw its full-row flyout across the chat pane. Claim the hover
    // (return this) whenever the pointer is inside the strip so the Host
    // sends us on_pointer_leave() the moment it moves onto the chat pane or
    // out of the window — otherwise the flyout would never dismiss.
    if (icon_only_ && visible() && contains_world(world))
    {
        const tk::Point local{world.x - bounds_.x, world.y - bounds_.y};
        std::string hovered;
        if (const auto* r = room_row_at_(local)) // spaces included in icon mode
        {
            hovered = r->id;
        }
        if (hovered != icon_only_hover_room_)
        {
            icon_only_hover_room_ = std::move(hovered);
            if (dirty)
            {
                *dirty = true;
            }
            if (auto* h = host())
            {
                h->request_repaint();
            }
        }
        if (list_)
        {
            list_->on_pointer_leave(); // the flyout is the hover feedback
        }
        return this;
    }

    return tk::Widget::dispatch_pointer_move(world, dirty);
}

void RoomListView::on_pointer_leave()
{
    sticky_hovered_ = false;
    if (list_)
    {
        list_->on_pointer_leave();
    }
    if (!icon_only_hover_room_.empty())
    {
        icon_only_hover_room_.clear();
        if (auto* h = host())
        {
            h->request_repaint();
        }
    }
}

const tesseract::RoomInfo* RoomListView::room_row_at_(tk::Point local) const
{
    if (!list_ || local.y < search_header_h())
    {
        return nullptr;
    }
    tk::Point list_local{local.x, local.y - search_header_h()};
    int idx = list_->index_at(list_local);
    if (idx < 0 || static_cast<std::size_t>(idx) >= items_.size())
    {
        return nullptr;
    }
    const auto& item = items_[static_cast<std::size_t>(idx)];
    if (item.kind != Item::Kind::Room)
    {
        return nullptr;
    }
    const auto& rooms = section_rooms_[item.section];
    if (item.room_idx < 0 || std::cmp_greater_equal(item.room_idx, rooms.size()))
    {
        return nullptr;
    }
    return rooms[item.room_idx];
}

const tesseract::RoomInfo* RoomListView::room_at_(tk::Point local) const
{
    const auto* r = room_row_at_(local);
    // Spaces get no selection / context menu — only real joined rooms.
    return (r && !r->is_space) ? r : nullptr;
}

std::string RoomListView::room_id_at_(tk::Point local) const
{
    const auto* r = room_at_(local);
    if (!r)
    {
        return {};
    }
    return r->id;
}

bool RoomListView::on_right_click(tk::Point local)
{
    if (!room_context_menu_)
    {
        return false;
    }
    // The pinned section header covers the row under it.
    if (sticky_band_contains_(sticky_header_(), {bounds_.x + local.x, bounds_.y + local.y}))
    {
        return false;
    }

    const auto* row = room_row_at_(local);
    if (!row)
    {
        return false;
    }
    if (row->is_space)
    {
        return open_space_context_menu_(*row, local);
    }
    const auto* room = row;
    const std::string room_id = room->id;

    const bool in_tab = room_open_in_tab_provider_ && room_open_in_tab_provider_(room_id);
    const bool in_window = room_open_in_window_provider_ && room_open_in_window_provider_(room_id);

    std::vector<PopupMenu::Item> items;

    PopupMenu::Item open_tab;
    open_tab.svg_icon = kOpenInTabSvg;
    open_tab.label = tk::tr("Open in tab");
    open_tab.enabled = !in_tab;
    open_tab.on_selected = [this, room_id]
    {
        if (on_open_in_tab_requested)
        {
            on_open_in_tab_requested(room_id);
        }
    };
    items.push_back(std::move(open_tab));

    PopupMenu::Item open_window;
    open_window.svg_icon = kOpenInWindowSvg;
    open_window.label = tk::tr("Open in window");
    open_window.enabled = !in_window;
    open_window.on_selected = [this, room_id]
    {
        if (on_open_in_window_requested)
        {
            on_open_in_window_requested(room_id);
        }
    };
    items.push_back(std::move(open_window));

    PopupMenu::Item sep;
    sep.is_separator = true;
    items.push_back(std::move(sep));

    PopupMenu::Item mark_read;
    mark_read.svg_icon = kMarkReadSvg;
    mark_read.label = tk::tr("Mark as read");
    mark_read.enabled = room->unread_count > 0 || room->notification_count > 0;
    mark_read.on_selected = [this, room_id]
    {
        if (on_mark_read_requested)
        {
            on_mark_read_requested(room_id);
        }
    };
    items.push_back(std::move(mark_read));

    PopupMenu::Item sep2;
    sep2.is_separator = true;
    items.push_back(std::move(sep2));

    PopupMenu::Item leave;
    leave.svg_icon = kLeaveRoomSvg;
    leave.label = tk::tr("Leave room");
    leave.destructive = true;
    leave.on_selected = [this, room_id]
    {
        if (on_leave_room_requested)
        {
            on_leave_room_requested(room_id);
        }
    };
    items.push_back(std::move(leave));

    // A zero-width anchor at the click point puts the menu's left edge at the
    // cursor, opening it to the right of it whatever its (label-driven) width.
    const tk::Rect anchor_world{bounds_.x + local.x, bounds_.y + local.y, 0.0f, 0.0f};
    room_context_menu_->open(std::move(items), anchor_world);
    return true;
}

bool RoomListView::open_space_context_menu_(const tesseract::RoomInfo& space, tk::Point local)
{
    const std::string space_id = space.id;
    std::vector<PopupMenu::Item> items;

    PopupMenu::Item pin;
    pin.svg_icon = kPinSvg;
    pin.label = tk::tr("Pin to sidebar");
    pin.on_selected = [this, space_id]
    {
        if (on_pin_space_requested)
        {
            on_pin_space_requested(space_id);
        }
    };
    items.push_back(std::move(pin));

    PopupMenu::Item sep;
    sep.is_separator = true;
    items.push_back(std::move(sep));

    PopupMenu::Item leave;
    leave.svg_icon = kLeaveRoomSvg;
    leave.label = tk::tr("Leave space");
    leave.destructive = true;
    leave.on_selected = [this, space_id]
    {
        if (on_leave_room_requested)
        {
            on_leave_room_requested(space_id);
        }
    };
    items.push_back(std::move(leave));

    const tk::Rect anchor_world{bounds_.x + local.x, bounds_.y + local.y, 0.0f, 0.0f};
    room_context_menu_->open(std::move(items), anchor_world);
    return true;
}

void RoomListView::on_popup_dismiss()
{
    if (room_context_menu_)
    {
        room_context_menu_->close();
    }
}

tk::Rect RoomListView::room_row_rect_for_test(const std::string& room_id) const
{
    int idx = item_index_for_room_(room_id);
    if (idx < 0 || !list_)
    {
        return {};
    }
    tk::Rect r = list_->row_world_rect(idx);
    if (r.empty())
    {
        return r;
    }
    // row_world_rect() returns true world coords (list_'s own bounds_ already
    // account for this view's world offset + the search header). Convert to
    // THIS view's own local coords, which on_right_click expects.
    r.x -= bounds_.x;
    r.y -= bounds_.y;
    return r;
}

const std::vector<PopupMenu::Item>& RoomListView::context_menu_items_for_test() const
{
    static const std::vector<PopupMenu::Item> kEmpty;
    return room_context_menu_ ? room_context_menu_->items_for_test() : kEmpty;
}

void RoomListView::paint_before_children(tk::PaintCtx& ctx)
{
    if (search_field_visible_)
    {
        tk::Rect header_rect{bounds_.x, bounds_.y, bounds_.w, kSearchBarH};
        ctx.canvas.fill_rect(header_rect, ctx.theme.palette.sidebar_bg);
        tk::Rect sep{bounds_.x, bounds_.y + kSearchBarH - 1.0f, bounds_.w, 1.0f};
        ctx.canvas.fill_rect(sep, ctx.theme.palette.border);

        // Search field card — same style as the compose input.
        if (!search_field_rect_.empty())
        {
            ctx.canvas.fill_rounded_rect(search_field_rect_, 6.0f,
                                         ctx.theme.palette.compose_card_bg);
            ctx.canvas.stroke_rounded_rect(search_field_rect_, 6.0f,
                                           ctx.theme.palette.border_strong, 1.0f);
        }

        // Accent "+" and muted "×" glyphs; the buttons paint themselves
        // (hover/press fill included) as ordinary children.
        join_btn_->set_icon_color_override(ctx.theme.palette.accent);
        clear_btn_->set_icon_color_override(ctx.theme.palette.text_muted);
    }
}

void RoomListView::paint_after_children(tk::PaintCtx& ctx)
{
    // paint_children() (called just before this) already painted list_ (if
    // visible) and registered room_context_menu_ as the active popup if open
    // — PopupMenu::paint() self-gates on is_open(), so painting it
    // unconditionally as an ordinary child is equivalent to the old explicit
    // is_open() guard here.

    // Sticky section header: pin the current section's header to the top
    // of the list while its rows occupy the viewport, painted on top of the
    // freshly-drawn rows. Reuses the adapter's header renderer so it is
    // pixel-identical to a real header.
    if (!list_ || !list_->visible())
    {
        return;
    }
    StickyHeader s = sticky_header_();
    if (s.show && adapter_)
    {
        const float list_top = bounds_.y + search_header_h();
        tk::Rect area{bounds_.x, list_top, bounds_.w,
                      std::max(0.0f, bounds_.h - search_header_h())};
        tk::ClipScope clip(ctx.canvas, area);
        tk::Rect sb{bounds_.x, s.world_y, bounds_.w, room_list_header_h()};
        adapter_->paint_row(static_cast<std::size_t>(s.header_item), ctx, sb, false,
                            sticky_hovered_);
    }
}

bool RoomListView::on_pointer_down(tk::Point local)
{
    if (!list_)
    {
        return false;
    }
    if (local.y < search_header_h())
    {
        return false;
    }
    tk::Point list_local{local.x, local.y - search_header_h()};
    return list_->on_pointer_down(list_local);
}

void RoomListView::on_pointer_up(tk::Point local, bool inside_self)
{
    // Sticky-header click → toggle the pinned section (press claimed in
    // dispatch_pointer_down). Only fires when released back over the band.
    if (press_sticky_section_ >= 0)
    {
        int sec = press_sticky_section_;
        press_sticky_section_ = -1;
        if (inside_self)
        {
            tk::Point world{local.x + bounds_.x, local.y + bounds_.y};
            StickyHeader s = sticky_header_();
            if (s.section == sec && sticky_band_contains_(s, world))
            {
                toggle_section_collapsed_(sec);
            }
        }
        return;
    }
    if (!list_)
    {
        return;
    }
    tk::Point list_local{local.x, local.y - search_header_h()};
    bool inside_list = inside_self && local.y >= search_header_h();
    list_->on_pointer_up(list_local, inside_list);
}

} // namespace tesseract::views
