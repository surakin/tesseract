#include "CallLobbyView.h"

#include "icons.h"
#include "tk/host.h"
#include "tk/i18n.h"

namespace tesseract::views
{

namespace
{
constexpr float kLobbyPadX = 24.0f;
constexpr float kLobbyToggleBtnSz = 48.0f;
constexpr float kLobbyToggleBtnGap = 16.0f;
constexpr float kLobbyToggleRowH = 64.0f;
constexpr float kLobbyActionBtnW = 120.0f;
constexpr float kLobbyActionBtnH = 40.0f;
constexpr float kLobbyActionBtnGap = 12.0f;
constexpr float kLobbyActionRowH = 80.0f;
constexpr float kLobbyToggleIconPx = 22.0f;
constexpr float kLobbyErrorRowH = 28.0f;
// The preview tile is dark in every theme, so the strip labels over it use
// the tile's own light text colour rather than the themed default.
constexpr tk::Color kLobbyStripText{255, 255, 255, 230};
} // namespace

CallLobbyView::CallLobbyView()
{
    auto tile = std::make_unique<ParticipantTile>();
    preview_tile_ = add_child(std::move(tile));

    auto err_label = tk::create_widget<tk::Label>(this, "");
    err_label->set_halign(tk::TextHAlign::Center);
    err_label->set_wrap(true);
    err_label->set_colour(kLobbyStripText);
    err_label->set_visible(false);
    cam_error_label_ = add_child(std::move(err_label));

    auto blocked_label = tk::create_widget<tk::Label>(this, "");
    blocked_label->set_halign(tk::TextHAlign::Center);
    blocked_label->set_wrap(true);
    blocked_label->set_visible(false);
    blocked_label_ = add_child(std::move(blocked_label));

    auto mic =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    mic_btn_ = add_child(std::move(mic));
    mic_btn_->set_on_click(
        [this]
        {
            mic_enabled_ = !mic_enabled_;
            apply_preview_state_();
            if (repaint_requester_)
            {
                repaint_requester_();
            }
        });

    auto cam =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    cam_btn_ = add_child(std::move(cam));
    cam_btn_->set_on_click(
        [this]
        {
            cam_enabled_ = !cam_enabled_;
            if (cam_enabled_)
            {
                start_camera_();
            }
            else
            {
                stop_camera_();
            }
            apply_preview_state_();
            if (repaint_requester_)
            {
                repaint_requester_();
            }
        });

    auto join = tk::create_widget<tk::Button>(this, tk::tr("Join call"), std::function<void()>{},
                                              tk::Button::Variant::Primary);
    join_btn_ = add_child(std::move(join));
    join_btn_->set_on_click(
        [this]
        {
            const bool cam_failed = cam_error_ != tk::VideoCapture::Error::None;
            // Let go of the camera first: on_join opens it for the call, and a
            // lobby still holding it would make the call find it busy.
            stop_camera_();
            if (on_join)
            {
                const CallType type = (call_type_ == CallType::Audio && !cam_enabled_)
                                          ? CallType::Audio
                                          : CallType::Video;
                on_join(room_id_, slot_id_, type,
                        /*start_audio_muted=*/!mic_enabled_,
                        /*start_video_muted=*/type == CallType::Video &&
                            (!cam_enabled_ || cam_failed));
            }
            close();
        });

    auto settings =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    settings->set_icon(kWrenchSvg, kLobbyToggleIconPx);
    settings->set_accessible_name(tk::tr("Camera settings"));
    settings_btn_ = add_child(std::move(settings));
    settings_btn_->set_on_click(
        [this]
        {
            close();
            if (on_open_media_settings)
            {
                on_open_media_settings();
            }
        });

    auto cancel = tk::create_widget<tk::Button>(this, tk::tr("Cancel"), std::function<void()>{},
                                                tk::Button::Variant::Subtle);
    cancel_btn_ = add_child(std::move(cancel));
    cancel_btn_->set_on_click(
        [this]
        {
            if (on_cancel)
            {
                on_cancel();
            }
            close();
        });
}

CallLobbyView::~CallLobbyView()
{
    stop_camera_();
}

void CallLobbyView::open(std::string room_id, std::string slot_id, CallType type)
{
    room_id_ = std::move(room_id);
    slot_id_ = std::move(slot_id);
    mic_enabled_ = true;
    call_type_ = type;
    cam_enabled_ = type == CallType::Video;
    set_camera_error_(tk::VideoCapture::Error::None);
    open_ = true;
    set_visible(true);

    if (cam_enabled_)
    {
        start_camera_();
    }
    apply_preview_state_();
}

void CallLobbyView::close()
{
    if (!open_)
    {
        return;
    }
    open_ = false;
    stop_camera_();
    set_visible(false);
    room_id_.clear();
    slot_id_.clear();
    set_join_blocked({});
}

void CallLobbyView::set_avatar_provider(std::function<const tk::Image*(const std::string&)> fn)
{
    avatar_provider_ = std::move(fn);
    if (preview_tile_)
    {
        preview_tile_->set_avatar_provider(avatar_provider_);
    }
}

void CallLobbyView::set_repaint_requester(std::function<void()> fn)
{
    repaint_requester_ = std::move(fn);
    if (preview_tile_)
    {
        preview_tile_->set_repaint_requester(repaint_requester_);
    }
}

void CallLobbyView::set_join_blocked(const std::string& reason)
{
    join_blocked_ = !reason.empty();
    if (join_btn_)
    {
        join_btn_->set_enabled(!join_blocked_);
    }
    if (blocked_label_)
    {
        blocked_label_->set_text(reason);
        blocked_label_->set_visible(join_blocked_);
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void CallLobbyView::start_camera_()
{
    if (capture_)
    {
        return;
    }

    set_camera_error_(tk::VideoCapture::Error::None);
    capture_ = tk::VideoCapture::create();
    if (!capture_)
    {
        set_camera_error_(tk::VideoCapture::Error::NoDevice);
        return;
    }

    capture_->set_bgra_callback(
        [this](const std::uint8_t* bgra, std::uint32_t w, std::uint32_t h)
        {
            auto buf = std::make_shared<std::vector<std::uint8_t>>(
                bgra, bgra + static_cast<std::size_t>(w) * h * 4);
            std::lock_guard<std::mutex> lk(frame_mu_);
            pending_frame_ = std::move(buf);
            frame_w_ = w;
            frame_h_ = h;
        });
    capture_->start();
    // Synchronous failures (no device node, permission) are known already.
    if (capture_ && capture_->error() != tk::VideoCapture::Error::None)
    {
        set_camera_error_(capture_->error());
    }
}

void CallLobbyView::stop_camera_()
{
    if (capture_)
    {
        capture_->stop();
        capture_.reset();
    }
    std::lock_guard<std::mutex> lk(frame_mu_);
    pending_frame_.reset();
    frame_w_ = frame_h_ = 0;
}

void CallLobbyView::set_camera_error_(tk::VideoCapture::Error err)
{
    cam_error_ = err;
    const bool failed = err != tk::VideoCapture::Error::None;
    if (failed)
    {
        stop_camera_();
        cam_enabled_ = false;
        apply_preview_state_();
    }
    if (cam_error_label_)
    {
        cam_error_label_->set_text(tk::VideoCapture::describe(err));
        cam_error_label_->set_visible(failed);
    }
    if (failed && repaint_requester_)
    {
        repaint_requester_();
    }
}

void CallLobbyView::apply_preview_state_()
{
    if (!preview_tile_)
    {
        return;
    }

    ParticipantTile::State s;
    s.participant_id = "self";
    s.user_id = local_user_id_;
    s.is_self = true;
    s.audio_muted = !mic_enabled_;
    s.video_muted = !cam_enabled_;
    {
        std::lock_guard<std::mutex> lk(frame_mu_);
        s.pending_bgra = pending_frame_;
        s.pending_w = frame_w_;
        s.pending_h = frame_h_;
    }
    preview_tile_->set_state(std::move(s));
}

tk::Size CallLobbyView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void CallLobbyView::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;
    if (!open_)
    {
        return;
    }

    // A join-blocked reason takes its own strip at the top of the action row,
    // directly above Cancel/Join; the row grows to make room for it.
    const float blocked_h = join_blocked_ ? kLobbyErrorRowH : 0.0f;
    const float action_y = bounds.y + bounds.h - kLobbyActionRowH - blocked_h;
    const float toggle_y = action_y - kLobbyToggleRowH;
    const float preview_y = bounds.y;
    const float preview_h = std::max(0.0f, toggle_y - preview_y);

    if (preview_tile_)
    {
        preview_tile_->arrange(
            ctx, {bounds.x + kLobbyPadX, preview_y, bounds.w - kLobbyPadX * 2.0f, preview_h});
    }
    if (blocked_label_ && join_blocked_)
    {
        // Centre the reason, both ways, in its strip at the label's own
        // natural size rather than trusting the text alignment.
        const float strip_w = bounds.w - kLobbyPadX * 2.0f;
        const tk::Size sz = blocked_label_->measure(ctx, {strip_w, kLobbyErrorRowH});
        const float w = std::min(strip_w, sz.w);
        const float h = std::min(kLobbyErrorRowH, sz.h);
        blocked_label_->arrange(
            ctx, {bounds.x + (bounds.w - w) * 0.5f, action_y + (kLobbyErrorRowH - h) * 0.5f, w, h});
    }
    // Camera failure reason: a strip along the bottom of the preview, just
    // above the toggles it explains.
    if (cam_error_label_)
    {
        cam_error_label_->arrange(ctx, {bounds.x + kLobbyPadX,
                                        std::max(preview_y, toggle_y - kLobbyErrorRowH),
                                        bounds.w - kLobbyPadX * 2.0f, kLobbyErrorRowH});
    }

    // Mic/camera/settings toggle row, centred.
    const float toggle_total_w = kLobbyToggleBtnSz * 3.0f + kLobbyToggleBtnGap * 2.0f;
    float tx = bounds.x + (bounds.w - toggle_total_w) * 0.5f;
    const float toggle_btn_y = toggle_y + (kLobbyToggleRowH - kLobbyToggleBtnSz) * 0.5f;
    if (mic_btn_)
    {
        mic_btn_->arrange(ctx, {tx, toggle_btn_y, kLobbyToggleBtnSz, kLobbyToggleBtnSz});
        tx += kLobbyToggleBtnSz + kLobbyToggleBtnGap;
    }
    if (cam_btn_)
    {
        cam_btn_->arrange(ctx, {tx, toggle_btn_y, kLobbyToggleBtnSz, kLobbyToggleBtnSz});
        tx += kLobbyToggleBtnSz + kLobbyToggleBtnGap;
    }
    if (settings_btn_)
    {
        settings_btn_->arrange(ctx, {tx, toggle_btn_y, kLobbyToggleBtnSz, kLobbyToggleBtnSz});
    }

    // Join/Cancel row, centred, at the bottom.
    const float action_total_w = kLobbyActionBtnW * 2.0f + kLobbyActionBtnGap;
    float ax = bounds.x + (bounds.w - action_total_w) * 0.5f;
    const float action_btn_y = action_y + blocked_h + (kLobbyActionRowH - kLobbyActionBtnH) * 0.5f;
    if (cancel_btn_)
    {
        cancel_btn_->arrange(ctx, {ax, action_btn_y, kLobbyActionBtnW, kLobbyActionBtnH});
        ax += kLobbyActionBtnW + kLobbyActionBtnGap;
    }
    if (join_btn_)
    {
        join_btn_->arrange(ctx, {ax, action_btn_y, kLobbyActionBtnW, kLobbyActionBtnH});
    }
}

void CallLobbyView::paint(tk::PaintCtx& ctx)
{
    if (!open_ || bounds_.h <= 0.0f)
    {
        return;
    }

    // Themed panel background (not a fixed dark scrim) so the ordinary
    // Primary/Subtle button styling — designed for the app's own light/dark
    // palette, not a permanently-black backdrop — stays legible in both
    // themes.
    ctx.canvas.fill_rect(bounds_, ctx.theme.palette.bg);

    // A capture failure is posted from a backend thread (or during start());
    // the lobby repaints continuously while the camera is on, so polling here
    // picks it up without marshalling a callback.
    if (capture_ && capture_->error() != tk::VideoCapture::Error::None)
    {
        set_camera_error_(capture_->error());
    }

    // Pull in the latest camera frame (captured on a background thread) and
    // hand it to the preview tile here, on the UI thread — mirrors
    // CameraWidget's paint-time frame pickup.
    if (cam_enabled_)
    {
        std::shared_ptr<std::vector<std::uint8_t>> frame;
        std::uint32_t w = 0, h = 0;
        {
            std::lock_guard<std::mutex> lk(frame_mu_);
            frame = pending_frame_;
            w = frame_w_;
            h = frame_h_;
        }
        if (frame && preview_tile_)
        {
            preview_tile_->push_video_frame(w, h, std::move(frame));
        }
    }

    if (preview_tile_)
    {
        preview_tile_->paint(ctx);
    }
    if (cam_error_label_ && cam_error_label_->visible())
    {
        cam_error_label_->paint(ctx);
    }
    if (blocked_label_ && blocked_label_->visible())
    {
        blocked_label_->paint(ctx);
    }

    if (mic_btn_)
    {
        if (mic_enabled_)
        {
            mic_btn_->set_icon(kMicSvg, kLobbyToggleIconPx);
            mic_btn_->set_icon_color_override(std::nullopt);
        }
        else
        {
            mic_btn_->set_icon(kMicOffSvg, kLobbyToggleIconPx);
            mic_btn_->set_icon_color_override(ctx.theme.palette.destructive);
        }
        mic_btn_->set_accessible_name(mic_enabled_ ? tk::tr("Mute microphone")
                                                   : tk::tr("Unmute microphone"));
        mic_btn_->paint(ctx);
    }
    if (cam_btn_)
    {
        if (cam_enabled_)
        {
            cam_btn_->set_icon(kVideoSvg, kLobbyToggleIconPx);
            cam_btn_->set_icon_color_override(std::nullopt);
        }
        else
        {
            cam_btn_->set_icon(kVideoOffSvg, kLobbyToggleIconPx);
            cam_btn_->set_icon_color_override(ctx.theme.palette.destructive);
        }
        cam_btn_->set_accessible_name(cam_enabled_ ? tk::tr("Turn camera off")
                                                   : tk::tr("Turn camera on"));
        cam_btn_->paint(ctx);
    }
    if (settings_btn_)
    {
        settings_btn_->paint(ctx);
    }
    if (cancel_btn_)
    {
        cancel_btn_->paint(ctx);
    }
    if (join_btn_)
    {
        join_btn_->paint(ctx);
    }

    // Keep repainting while the camera is live so the preview stays smooth.
    if (cam_enabled_ && ctx.host)
    {
        ctx.host->request_repaint();
    }
}

bool CallLobbyView::on_pointer_down(tk::Point /*local*/)
{
    // Absorb any click on the lobby that no child (preview tile, toggle,
    // Join/Cancel) claimed, so it can't fall through to the timeline/
    // compose bar it covers.
    return open_;
}

bool CallLobbyView::on_wheel(tk::Point /*local*/, float /*dx*/, float /*dy*/, bool /*is_touchpad*/)
{
    return open_;
}

} // namespace tesseract::views
