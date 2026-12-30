#pragma once
#include <tesseract/notifier.h>
#include "platform/linux/linux_notification_reply.h"
#include <QDBusInterface>
#include <QObject>
#include <functional>
#include <string>

class LinuxNotifierQt final : public QObject, public tesseract::INotifier
{
    Q_OBJECT
public:
    // on_activate: (room_id, event_id, activation_token). Token is empty when
    // unavailable; non-empty on Wayland via the XDG Desktop Portal
    // ActionInvoked signal.
    // on_reply: (room_id, event_id, reply_text), fired from either the
    // KDE-only legacy D-Bus "inline-reply" extension, or the portal's
    // standardized "im.reply-with-text" button purpose (interface v2+) —
    // see ui/shared/platform/linux/linux_notification_reply.h for both. Never fires when
    // neither is supported. Deliberately separate from on_activate — a
    // reply must not switch account or navigate, unlike a click.
    explicit LinuxNotifierQt(std::string account_id,
                             std::function<void(std::string, std::string, std::string)> on_activate,
                             std::function<void(std::string, std::string, std::string)> on_reply,
                             QObject* parent = nullptr);
    ~LinuxNotifierQt() override = default;
    void notify(const tesseract::Notification& n) override;

private slots:
    void onActionInvoked(uint id, const QString& action);
    void onNotificationClosed(uint id, uint reason);
    void onPortalActionInvoked(const QString& notification_id, const QString& action,
                               const QVariantList& parameter);
    void onNotificationReplied(uint id, const QString& text);
    // KDE/GNOME de-facto extension: fires before ActionInvoked with a
    // Wayland xdg_activation_v1 token for this notification, so long as
    // notify() sent a "desktop-entry" hint the daemon can resolve. Stashed
    // in correlation_ until the matching ActionInvoked arrives.
    void onActivationToken(uint id, const QString& token);

private:
    static bool use_portal();

    QDBusInterface iface_;
    QDBusInterface portal_;
    std::string account_id_;
    std::function<void(std::string, std::string, std::string)> on_activate_;
    std::function<void(std::string, std::string, std::string)> on_reply_;
    // Both probed ONCE, synchronously, in the constructor — deliberately NOT
    // a lazily-computed function-local static. A blocking QDBusInterface
    // call pumps the Qt event loop while it waits for the reply; if that
    // pump dispatches a *different* account's queued notify() call before
    // the first probe's magic-static initialization completes, the second
    // call reenters the same not-yet-initialized static from the same
    // thread — undefined behavior (observed in practice as a permanent
    // wedge: notify() calls stop reaching the daemon at all, for every
    // account, for the rest of the process). Doing the probe once up front,
    // before this object is reachable from any notify() call, avoids the
    // hazard entirely; the minor per-account redundancy is a fair trade.
    bool legacy_reply_supported_ = false;
    bool portal_reply_supported_ = false;
    // Notification-id <-> room/event correlation and pending activation
    // tokens, shared verbatim with LinuxNotifierGtk — see its definition for
    // why this is composition rather than a base class.
    tesseract::linux_notify::NotificationCorrelation correlation_;
};
