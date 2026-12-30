#include "QRGrantView.h"

#include "tk/i18n.h"

#include <tesseract/client.h>

#include <cctype>
#include <string_view>

namespace tesseract::views
{

namespace
{

constexpr float kQRGrantCardWidth = 360.0f;
constexpr float kQRGrantCardPadding = 24.0f;
constexpr float kQRGrantCardSpacing = 12.0f;
constexpr float kQrSize = 240.0f;
constexpr float kButtonH = 36.0f;
constexpr float kQRGrantFieldH = 36.0f;

} // namespace

bool QRGrantView::is_secure_auth_uri(const std::string& uri)
{
    static constexpr std::string_view kScheme = "https://";
    if (uri.size() <= kScheme.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < kScheme.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(uri[i])) != kScheme[i])
        {
            return false;
        }
    }
    // A host must follow: not another separator, whitespace or a control byte.
    const unsigned char first = static_cast<unsigned char>(uri[kScheme.size()]);
    return first != '/' && first != '?' && first != '#' && first != '@' && first > ' ' &&
           first != 0x7f;
}

QRGrantView::QRGrantView()
{
    rebuild_tree_();
}

void QRGrantView::rebuild_tree_()
{
    auto card = tk::create_widget<tk::VBox>(this);
    card->set_padding(tk::Edges::all(kQRGrantCardPadding))
        .set_spacing(kQRGrantCardSpacing)
        .set_cross(tk::Cross::Stretch)
        .set_main(tk::Main::Start);

    auto status = tk::create_widget<tk::Label>(this, "", tk::FontRole::Body);
    status->set_halign(tk::TextHAlign::Center);
    status->set_wrap(true);

    auto qr = tk::create_widget<tk::ImageView>(this, nullptr, tk::ImageView::ContentMode::Contain);
    qr->set_size({kQrSize, kQrSize});
    qr->set_visible(false);

    const std::function<void()> submit_code = [this]
    {
        int v = -1;
        try
        {
            v = std::stoi(check_code_text_);
        }
        catch (...)
        {
            // Not a number; handled below.
        }
        // A bad or empty code keeps Confirm enabled so it can be corrected.
        const auto client = client_.lock();
        if (!client || v < 0 || v > 255)
        {
            return;
        }
        client->submit_qr_check_code(static_cast<uint8_t>(v));
        // Prevent double-submit while the worker is still in await_qr_auth().
        confirm_btn_->set_enabled(false);
    };

    std::unique_ptr<tk::TextField> check_input;
    if (host())
    {
        check_input = tk::create_widget<tk::TextField>(this, kQRGrantFieldH);
        check_input->set_on_changed(
            [this](const std::string& text)
            {
                check_code_text_ = text;
            });
        check_input->set_on_submit(submit_code);
        check_input->set_visible(false);
    }

    auto confirm = tk::create_widget<tk::Button>(this, tk::tr("Confirm"), std::function<void()>{},
                                                 tk::Button::Variant::Primary);
    confirm->set_min_size({0.0f, kButtonH});
    confirm->set_on_click(submit_code);
    confirm->set_visible(false);

    auto cancel = tk::create_widget<tk::Button>(this, tk::tr("Cancel"), std::function<void()>{},
                                                tk::Button::Variant::Subtle);
    cancel->set_min_size({0.0f, kButtonH});
    cancel->set_on_click(
        [this]
        {
            this->cancel();
        });
    cancel->set_visible(false);

    auto close = tk::create_widget<tk::Button>(this, tk::tr("Close"), std::function<void()>{},
                                               tk::Button::Variant::Primary);
    close->set_min_size({0.0f, kButtonH});
    close->set_on_click(
        [this]
        {
            if (on_done_)
            {
                on_done_();
            }
        });
    close->set_visible(false);

    auto retry = tk::create_widget<tk::Button>(this, tk::tr("Try again"), std::function<void()>{},
                                               tk::Button::Variant::Primary);
    retry->set_min_size({0.0f, kButtonH});
    retry->set_on_click(
        [this]
        {
            start();
        });
    retry->set_visible(false);

    status_lbl_ = card->add_child(std::move(status));
    qr_view_ = card->add_child(std::move(qr));
    if (check_input)
    {
        check_input_field_ = card->add_child(std::move(check_input));
    }
    confirm_btn_ = card->add_child(std::move(confirm));
    cancel_btn_ = card->add_child(std::move(cancel));
    close_btn_ = card->add_child(std::move(close));
    retry_btn_ = card->add_child(std::move(retry));

    card_ = add_child(std::move(card));
}

// ---------------------------------------------------------------------------
// State machine
// ---------------------------------------------------------------------------

void QRGrantView::set_state_(State s)
{
    state_ = s;
    if (!card_)
    {
        return;
    }

    // Hide everything, then show per state.
    qr_view_->set_visible(false);
    if (check_input_field_)
    {
        check_input_field_->set_visible(false);
    }
    confirm_btn_->set_visible(false);
    cancel_btn_->set_visible(false);
    close_btn_->set_visible(false);
    retry_btn_->set_visible(false);
    status_lbl_->set_colour({});

    switch (s)
    {
    case State::Loading:
        status_lbl_->set_text(tk::tr("Setting up secure channel\xe2\x80\xa6"));
        cancel_btn_->set_label(tk::tr("Cancel"));
        cancel_btn_->set_visible(true);
        break;

    case State::ShowQR:
        status_lbl_->set_text(tk::tr("Scan this QR code with the device you want to link"));
        qr_view_->set_visible(true);
        cancel_btn_->set_label(tk::tr("Cancel"));
        cancel_btn_->set_visible(true);
        break;

    case State::CheckCode:
        status_lbl_->set_text(
            tk::tr("Enter the numeric code shown on the device you are linking:"));
        if (check_input_field_)
        {
            check_input_field_->set_visible(true);
        }
        confirm_btn_->set_enabled(true);
        confirm_btn_->set_visible(true);
        cancel_btn_->set_label(tk::tr("Cancel"));
        cancel_btn_->set_visible(true);
        break;

    case State::WaitingForAuth:
        status_lbl_->set_text(tk::tr("Approve the sign-in in your browser\xe2\x80\xa6"));
        cancel_btn_->set_label(tk::tr("Cancel"));
        cancel_btn_->set_visible(true);
        break;

    case State::Done:
        status_lbl_->set_text(tk::tr("Device linked successfully."));
        close_btn_->set_visible(true);
        break;

    case State::Error:
        status_lbl_->set_text(error_msg_);
        retry_btn_->set_visible(true);
        cancel_btn_->set_label(tk::tr("Close"));
        cancel_btn_->set_visible(true);
        break;
    }
}

// ---------------------------------------------------------------------------
// Client wiring
// ---------------------------------------------------------------------------

void QRGrantView::set_client(std::shared_ptr<tesseract::Client> c)
{
    client_ = c;
}

// ---------------------------------------------------------------------------
// Flow
// ---------------------------------------------------------------------------

void QRGrantView::start()
{
    const auto client = client_.lock();
    if (!client)
    {
        return;
    }
    if (cancelled_)
    {
        cancelled_->store(true); // a previous run, if any, is now stale
    }
    join_worker_();
    alive_ = std::make_shared<bool>(true);
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    qr_pixels_.clear();
    qr_image_.reset();
    set_state_(State::Loading);
    if (relayout_)
    {
        relayout_();
    }

    // `this` is only used inside the posted closures, behind `alive`.
    auto run = [this, c = client, cancelled = cancelled_, post = post_to_ui_,
                alive = std::weak_ptr<bool>(alive_)]
    {
        // Step 1: generate QR bitmap
        auto bitmap = c->begin_qr_grant();
        if (cancelled->load())
        {
            return;
        }
        if (!bitmap)
        {
            post(
                [alive, this, msg = bitmap.message]
                {
                    if (auto p = alive.lock())
                    {
                        error_msg_ = msg;
                        set_state_(State::Error);
                        if (relayout_)
                        {
                            relayout_();
                        }
                    }
                });
            return;
        }

        // Step 2: show QR
        post(
            [alive, this, pixels = bitmap.pixels, side = bitmap.side]
            {
                if (auto p = alive.lock())
                {
                    qr_pixels_ = pixels;
                    qr_side_ = side;
                    qr_image_.reset(); // re-create in next paint
                    last_factory_ = nullptr;
                    set_state_(State::ShowQR);
                    if (relayout_)
                    {
                        relayout_();
                    }
                }
            });

        // Step 3: wait for phone scan
        auto scanned = c->await_qr_scanned();
        if (cancelled->load())
        {
            return;
        }
        if (!scanned)
        {
            post(
                [alive, this, msg = scanned.message]
                {
                    if (auto p = alive.lock())
                    {
                        error_msg_ = msg;
                        set_state_(State::Error);
                        if (relayout_)
                        {
                            relayout_();
                        }
                    }
                });
            return;
        }
        post(
            [alive, this]
            {
                if (auto p = alive.lock())
                {
                    set_state_(State::CheckCode);
                    if (relayout_)
                    {
                        relayout_();
                    }
                }
            });

        // Step 4: blocks until check code is submitted AND Rust reaches WaitingForAuth
        auto auth = c->await_qr_auth();
        if (cancelled->load())
        {
            return;
        }
        if (!auth)
        {
            post(
                [alive, this, msg = auth.message]
                {
                    if (auto p = alive.lock())
                    {
                        error_msg_ = msg;
                        set_state_(State::Error);
                        if (relayout_)
                        {
                            relayout_();
                        }
                    }
                });
            return;
        }
        post(
            [alive, this, uri = auth.verification_uri]
            {
                if (auto p = alive.lock())
                {
                    if (!is_secure_auth_uri(uri))
                    {
                        // Stop this run: left waiting, it would consume the
                        // result of the next one.
                        cancelled_->store(true);
                        if (const auto client = client_.lock())
                        {
                            client->cancel_qr_grant();
                        }
                        error_msg_ =
                            tk::tr("The sign-in address from the other device is not a secure "
                                   "web address, so it was not opened.");
                        set_state_(State::Error);
                        if (relayout_)
                        {
                            relayout_();
                        }
                        return;
                    }
                    if (open_browser_)
                    {
                        open_browser_(uri);
                    }
                    set_state_(State::WaitingForAuth);
                    if (relayout_)
                    {
                        relayout_();
                    }
                }
            });

        // Step 5: wait for completion
        auto complete = c->await_qr_complete();
        if (cancelled->load())
        {
            return;
        }
        if (!complete)
        {
            post(
                [alive, this, msg = complete.message]
                {
                    if (auto p = alive.lock())
                    {
                        error_msg_ = msg;
                        set_state_(State::Error);
                        if (relayout_)
                        {
                            relayout_();
                        }
                    }
                });
            return;
        }
        post(
            [alive, this]
            {
                if (auto p = alive.lock())
                {
                    set_state_(State::Done);
                    if (relayout_)
                    {
                        relayout_();
                    }
                }
            });
    };

    if (run_async_)
    {
        run_async_(std::move(run));
    }
    else
    {
        worker_ = std::thread(std::move(run));
    }
}

void QRGrantView::cancel()
{
    shutdown();
    if (on_cancel_)
    {
        on_cancel_();
    }
}

void QRGrantView::shutdown()
{
    // Only a view that started a grant cancels one: another window sharing
    // this client may be running its own.
    if (cancelled_)
    {
        cancelled_->store(true);
        if (const auto client = client_.lock())
        {
            client->cancel_qr_grant();
        }
        cancelled_.reset();
    }
    join_worker_();
}

QRGrantView::~QRGrantView()
{
    shutdown();
}

void QRGrantView::join_worker_()
{
    if (worker_.joinable())
    {
        worker_.join();
    }
}

void QRGrantView::on_theme_changed(const tk::Theme& t)
{
    if (check_input_field_)
    {
        check_input_field_->set_text_color(t.palette.text_primary);
    }
}

void QRGrantView::set_visible(bool v)
{
    tk::Widget::set_visible(v);
    if (!v && check_input_field_)
    {
        check_input_field_->set_visible(false);
    }
}

// ---------------------------------------------------------------------------
// Widget tree
// ---------------------------------------------------------------------------

tk::Size QRGrantView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void QRGrantView::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;
    if (!card_)
    {
        return;
    }

    tk::Size card_size = card_->measure(ctx, {kQRGrantCardWidth, bounds.h});
    float card_w = std::min(kQRGrantCardWidth, bounds.w);
    float card_h = std::min(card_size.h, bounds.h);
    float card_x = bounds.x + (bounds.w - card_w) * 0.5f;
    float card_y = bounds.y + (bounds.h - card_h) * 0.5f;
    card_->arrange(ctx, {card_x, card_y, card_w, card_h});
}

void QRGrantView::paint_before_children(tk::PaintCtx& ctx)
{
    ctx.canvas.fill_rect(bounds_, ctx.theme.palette.bg);
    if (!card_)
    {
        return;
    }

    // Lazy QR image creation — factory is not available until paint.
    if (!qr_pixels_.empty() && (qr_image_ == nullptr || last_factory_ != &ctx.factory))
    {
        last_factory_ = &ctx.factory;
        qr_image_ = ctx.factory.create_image_rgba(qr_pixels_.data(), static_cast<int>(qr_side_),
                                                  static_cast<int>(qr_side_));
        if (qr_view_)
        {
            qr_view_->set_image(qr_image_.get());
        }
    }

    tk::Rect cb = card_->bounds();
    ctx.canvas.fill_rounded_rect(cb, 10.0f, ctx.theme.palette.chrome_bg);
    ctx.canvas.stroke_rounded_rect(cb, 10.0f, ctx.theme.palette.border, 1.0f);

    if (status_lbl_)
    {
        status_lbl_->set_colour(state_ == State::Error
                                    ? std::optional<tk::Color>(ctx.theme.palette.destructive)
                                    : std::nullopt);
    }
}

} // namespace tesseract::views
