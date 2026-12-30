#include "LinuxNotifier.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QGuiApplication>
#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QMetaType>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>
#include "platform/linux/linux_portal.h"
#include "tk/i18n.h"
#include "tk/image_sniff.h"

namespace
{

// Always QDBusMessage + asyncCall: a QDBusInterface introspects its service
// synchronously when constructed, so a hung or slow-to-activate one stalls the
// UI thread.
QDBusMessage notifications_call(const QString& method)
{
    return QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
                                          QStringLiteral("/org/freedesktop/Notifications"),
                                          QStringLiteral("org.freedesktop.Notifications"), method);
}

QDBusMessage portal_call(const QString& interface, const QString& method)
{
    return QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.portal.Desktop"),
                                          QStringLiteral("/org/freedesktop/portal/desktop"),
                                          interface, method);
}

// Several notification daemons (dunst, mako, GNOME Shell) render a subset
// of Pango markup in the body. Server-supplied message text must be escaped
// so it can't inject markup / garble the notification.
QString escape_markup(const std::string& s)
{
    return QString::fromStdString(s).toHtmlEscaped();
}

// The picture as a small PNG, or empty when it can't be decoded.
QByteArray notification_png(const std::vector<uint8_t>& pic)
{
    if (pic.empty())
    {
        return {};
    }
    // Peer-chosen bytes, decoded on the UI thread: refuse huge dimensions and
    // let the reader scale while it decodes.
    if (!tk::decode_size_allowed(pic, /*animated=*/false))
    {
        return {};
    }
    QByteArray raw = QByteArray::fromRawData(reinterpret_cast<const char*>(pic.data()),
                                             static_cast<qsizetype>(pic.size()));
    QBuffer buf(&raw);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    reader.setAutoTransform(true);
    if (const QSize native = reader.size(); native.isValid())
    {
        reader.setScaledSize(native.scaled(64, 64, Qt::KeepAspectRatio));
    }
    QImage img = reader.read();
    if (img.isNull())
    {
        return {};
    }

    QByteArray png;
    QBuffer out(&png);
    out.open(QIODevice::WriteOnly);
    if (!img.save(&out, "PNG"))
    {
        return {};
    }
    return png;
}

QString notification_dir()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
           QStringLiteral("/notifications");
}

// How many pictures stay on disk. Notify is asynchronous, so the daemon may
// still be about to read the previous ones.
constexpr int kKeptPictures = 8;

// Write the picture to a private file and return its file:// URI, or an empty
// string on failure. `kept` holds the files written so far, oldest first.
QString write_image_path(const std::vector<uint8_t>& pic, QStringList& kept)
{
    const QByteArray png = notification_png(pic);
    if (png.isEmpty())
    {
        return {};
    }

    // A fixed, world-visible path in the shared temp dir let another local
    // user pre-create a symlink there (clobbering a file) and read the image.
    // Use a per-user 0700 directory and a QTemporaryFile, which creates a new
    // 0600 file exclusively.
    const QString dir = notification_dir();
    if (!QDir().mkpath(dir))
    {
        return {};
    }
    QFile::setPermissions(dir,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    QTemporaryFile file(dir + QStringLiteral("/notif-XXXXXX.png"));
    if (!file.open() || file.write(png) != png.size())
    {
        return {};
    }
    file.setAutoRemove(false);
    kept.append(file.fileName());
    while (kept.size() > kKeptPictures)
    {
        QFile::remove(kept.takeFirst());
    }
    return QUrl::fromLocalFile(file.fileName()).toString(QUrl::FullyEncoded);
}

} // namespace

LinuxNotifierQt::LinuxNotifierQt(
    std::string account_id, std::function<void(std::string, std::string, std::string)> on_activate,
    std::function<void(std::string, std::string, std::string)> on_reply, QObject* parent)
    : QObject(parent), account_id_(std::move(account_id)), on_activate_(std::move(on_activate)),
      on_reply_(std::move(on_reply))
{
    QDBusConnection::sessionBus().connect("org.freedesktop.Notifications",
                                          "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications", "ActionInvoked", this,
                                          SLOT(onActionInvoked(uint, const QString&)));

    QDBusConnection::sessionBus().connect("org.freedesktop.Notifications",
                                          "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications", "NotificationClosed",
                                          this, SLOT(onNotificationClosed(uint, uint)));

    // KDE/GNOME de-facto extension (not in the base freedesktop.org spec):
    // fires just before ActionInvoked with a Wayland xdg_activation_v1 token,
    // provided notify() sends a "desktop-entry" hint the daemon can resolve
    // to this app. Daemons that don't implement it simply never fire this,
    // so subscribing unconditionally is safe.
    QDBusConnection::sessionBus().connect("org.freedesktop.Notifications",
                                          "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications", "ActivationToken", this,
                                          SLOT(onActivationToken(uint, const QString&)));

    // KDE Plasma-only extension: fired when the user submits text via the
    // inline-reply action (see ui/shared/platform/linux/linux_notification_reply.h). Other
    // daemons never emit this signal, so this connection is simply dormant
    // there — no capability check needed before subscribing.
    QDBusConnection::sessionBus().connect("org.freedesktop.Notifications",
                                          "/org/freedesktop/Notifications",
                                          "org.freedesktop.Notifications", "NotificationReplied",
                                          this, SLOT(onNotificationReplied(uint, const QString&)));

    // XDG Desktop Portal notification signal — includes an xdg_activation_v1
    // token on Wayland, enabling reliable window focus after notification click.
    QDBusConnection::sessionBus().connect(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Notification", "ActionInvoked", this,
        SLOT(onPortalActionInvoked(QString, QString, QVariantList)));

    const QDir dir(notification_dir());
    const QDateTime stale = QDateTime::currentDateTime().addSecs(-60);
    for (const QFileInfo& f : dir.entryInfoList({QStringLiteral("notif-*.png")}, QDir::Files))
    {
        if (f.lastModified() < stale)
        {
            QFile::remove(f.filePath());
        }
    }

    probe_capabilities_();
}

LinuxNotifierQt::~LinuxNotifierQt()
{
    // Pictures may come from encrypted rooms: none outlive the session.
    for (const QString& path : picture_files_)
    {
        QFile::remove(path);
    }
}

void LinuxNotifierQt::probe_capabilities_()
{
    auto bus = QDBusConnection::sessionBus();

    auto* caps = new QDBusPendingCallWatcher(
        bus.asyncCall(notifications_call(QStringLiteral("GetCapabilities"))), this);
    connect(caps, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher* w)
            {
                QDBusPendingReply<QStringList> reply = *w;
                if (!reply.isError())
                {
                    std::vector<std::string> v;
                    v.reserve(static_cast<std::size_t>(reply.value().size()));
                    for (const QString& s : reply.value())
                    {
                        v.push_back(s.toStdString());
                    }
                    legacy_reply_supported_ = tesseract::linux_notify::supports_inline_reply(v);
                }
                w->deleteLater();
            });

    QDBusMessage get =
        portal_call(QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    get << QStringLiteral("org.freedesktop.portal.Notification") << QStringLiteral("version");
    auto* version = new QDBusPendingCallWatcher(bus.asyncCall(get), this);
    connect(version, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher* w)
            {
                QDBusPendingReply<QDBusVariant> reply = *w;
                if (!reply.isError())
                {
                    portal_reply_supported_ = reply.value().variant().toUInt() >=
                                              tesseract::linux_notify::kPortalReplyMinVersion;
                }
                w->deleteLater();
            });
}

bool LinuxNotifierQt::use_portal()
{
    // Only Flatpak actually requires the portal — direct D-Bus calls to the
    // notification daemon are blocked by the sandbox's D-Bus proxy there.
    // Wayland used to route here too, for the portal's activation-token
    // support, but the legacy interface's own ActivationToken extension
    // (see the constructor) covers that on both KDE and GNOME without the
    // portal's downsides — notably being stuck on Notification interface
    // v1 on KDE as of this writing, with no inline-reply support at all on
    // that path (see ActivationToken's history/reasoning).
    return qEnvironmentVariableIsSet("FLATPAK_ID");
}

void LinuxNotifierQt::notify(const tesseract::Notification& n)
{
    // Prefer the message image / sticker, fall back to the room avatar.
    const std::vector<uint8_t>& pic = !n.image_bytes.empty() ? n.image_bytes : n.avatar_bytes;

    if (use_portal())
    {
        const QString pid = QString::fromStdString(
            tesseract::linux_portal::portal_notification_id(account_id_, n.room_id));
        // Record mapping so onPortalActionInvoked can look up the room. Each
        // notification for the same room reuses the same id (replacing the
        // prior one), so this just tracks the latest event_id per room.
        correlation_.record_portal(pid.toStdString(), n.room_id, n.event_id);
        // The portal's plain `body` is not parsed as markup (libportal sends
        // markup under a separate `markup-body` key), so it is sent unescaped.
        // Escaping here would show literal "&amp;" in Flatpak builds.
        QVariantMap portalMap{
            {"title", QString::fromStdString(
                          tesseract::linux_notify::notification_title(n.sender, n.room_name))},
            {"body", QString::fromStdString(n.body)},
            {"default-action", QStringLiteral("default")}};
        if (portal_reply_supported_)
        {
            // im.reply-with-text (portal interface v2+): a "category" of
            // im.received plus a button with this purpose gets the
            // compositor to render its own inline-reply widget. The
            // button's label IS genuinely shown (unlike the legacy KDE
            // extension below), so it's localized.
            portalMap[QStringLiteral("category")] =
                QString::fromUtf8(tesseract::linux_notify::kPortalImCategory);
            QVariantMap button{{QStringLiteral("label"), QString::fromStdString(tk::tr("Reply"))},
                               {QStringLiteral("action"),
                                QString::fromUtf8(tesseract::linux_notify::kPortalReplyAction)},
                               {QStringLiteral("purpose"),
                                QString::fromUtf8(tesseract::linux_notify::kPortalReplyPurpose)}};
            // "buttons" is aa{sv} (array of dict), not av (array of variant)
            // — a plain QVariantList of QVariantMap would marshal as the
            // latter. Building the QDBusArgument explicitly is the
            // documented Qt idiom for this kind of nested compound type.
            QDBusArgument buttons_arg;
            buttons_arg.beginArray(qMetaTypeId<QVariantMap>());
            buttons_arg << button;
            buttons_arg.endArray();
            portalMap[QStringLiteral("buttons")] = QVariant::fromValue(buttons_arg);
        }
        if (const QByteArray png = notification_png(pic); !png.isEmpty())
        {
            // "icon" is a serialised GIcon, (sv).
            QDBusArgument icon;
            icon.beginStructure();
            icon << QString::fromUtf8(tesseract::linux_portal::kBytesIconTag) << QDBusVariant(png);
            icon.endStructure();
            portalMap[QStringLiteral("icon")] = QVariant::fromValue(icon);
        }
        // Asynchronous: a slow or starting portal must not hold the UI thread.
        // The portal's reply is not used.
        QDBusMessage add = portal_call(QStringLiteral("org.freedesktop.portal.Notification"),
                                       QStringLiteral("AddNotification"));
        add << pid << portalMap;
        QDBusConnection::sessionBus().asyncCall(add);
        return;
    }

    // Write the avatar / image to a temp file and pass it as image-path.
    // This is simpler and more universally supported than the image-data
    // (iiibiiay) raw-pixel hint, which many daemons mishandle when the
    // value arrives as a bare QDBusArgument variant.
    QVariantMap hints;
    const QString img_path = write_image_path(pic, picture_files_);
    if (!img_path.isEmpty())
    {
        hints[QStringLiteral("image-path")] = img_path;
    }

    // Required for the daemon's ActivationToken signal to know which app to
    // mint a Wayland xdg_activation_v1 token for (see the ActivationToken
    // subscription in the constructor) — mirrors KDE's own
    // knotifications/src/notifybypopup.cpp exactly, including stripping a
    // ".desktop" suffix if present.
    QString desktop_entry = QGuiApplication::desktopFileName();
    if (desktop_entry.endsWith(QLatin1String(".desktop")))
    {
        desktop_entry.chop(8);
    }
    if (!desktop_entry.isEmpty())
    {
        hints[QStringLiteral("desktop-entry")] = desktop_entry;
    }

    // Always pass replaces_id=0 so every notification generates a fresh popup.
    // Using replaces causes the daemon to update the existing toast in place
    // without re-triggering the animation or sound, making subsequent messages
    // from the same room invisible to the user.
    QStringList actions{"default", QString::fromStdString(tk::tr("Open"))};
    if (legacy_reply_supported_)
    {
        // The label is unused by KDE for this special action id — it renders
        // its own hardcoded reply affordance instead. Not localized: this is
        // a protocol-level literal, must match KDE's hardcoded string.
        actions << QString::fromUtf8(tesseract::linux_notify::kInlineReplyAction)
                << QStringLiteral("Reply");
        // Plain text, not markup — these render as a widget placeholder /
        // button label in Plasma's own reply UI, not Pango-parsed body text,
        // so (unlike sender/body) they must not go through escape_markup.
        hints[QString::fromUtf8(tesseract::linux_notify::kHintPlaceholder)] =
            QString::fromStdString(tk::tr("Reply\xe2\x80\xa6"));
        hints[QString::fromUtf8(tesseract::linux_notify::kHintSubmitLabel)] =
            QString::fromStdString(tk::tr("Send"));
    }
    // Asynchronous: the daemon's reply carries the id this notification needs
    // for its later ActionInvoked, so it is recorded when the reply arrives.
    // A slow or starting daemon must not hold the UI thread for the call.
    QDBusMessage call = notifications_call(QStringLiteral("Notify"));
    call << QString("Tesseract") << 0u
         << QString("")
         // The summary is plain text; only the body takes markup.
         << QString::fromStdString(
                tesseract::linux_notify::notification_title(n.sender, n.room_name))
         << escape_markup(n.body) << actions << hints << 5000;
    QDBusPendingCall pending = QDBusConnection::sessionBus().asyncCall(call);
    auto* watcher = new QDBusPendingCallWatcher(pending, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, room_id = n.room_id, event_id = n.event_id](QDBusPendingCallWatcher* w)
            {
                QDBusPendingReply<uint> reply = *w;
                if (!reply.isError())
                {
                    correlation_.record(reply.value(), room_id, event_id);
                }
                w->deleteLater();
            });
}

void LinuxNotifierQt::onActionInvoked(uint id, const QString& /*action*/)
{
    if (auto found = correlation_.find(id))
    {
        // ActivationToken (if the daemon supports it) always arrives before
        // ActionInvoked for the same id — take_token() returns empty if the
        // daemon never sent one.
        on_activate_(found->room_id, found->event_id, correlation_.take_token(id));
    }
}

void LinuxNotifierQt::onNotificationClosed(uint id, uint /*reason*/)
{
    correlation_.forget(id);
}

void LinuxNotifierQt::onActivationToken(uint id, const QString& token)
{
    correlation_.stash_token(id, token.toStdString());
}

void LinuxNotifierQt::onNotificationReplied(uint id, const QString& text)
{
    auto found = correlation_.find(id);
    if (!found)
    {
        return; // stale id — daemon already closed/expired this toast
    }
    on_reply_(found->room_id, found->event_id, text.toStdString());
}

void LinuxNotifierQt::onPortalActionInvoked(const QString& notification_id, const QString& action,
                                            const QVariantList& parameter)
{
    auto found = correlation_.find_portal(notification_id.toStdString());
    if (!found)
    {
        return;
    }

    if (action == QString::fromUtf8(tesseract::linux_notify::kPortalReplyAction))
    {
        // im.reply-with-text: our action id isn't "app."-prefixed, so it's
        // non-exported — the daemon delivers the typed text as the third
        // element (index 2) of this signal's parameter array.
        if (parameter.size() >= 3)
        {
            on_reply_(found->room_id, found->event_id, parameter.at(2).toString().toStdString());
        }
        return;
    }

    // Click-to-open: the portal sends ActionInvoked with an av (array of
    // variants) whose elements are, in order: optional target, platform-data
    // a{sv} (portal >= 1.16, contains "activation-token" on Wayland),
    // optional response. Search for the first a{sv} element with the token.
    std::string token;
    const auto key = QStringLiteral("activation-token");
    for (const QVariant& v : parameter)
    {
        const QVariantMap m = qdbus_cast<QVariantMap>(v);
        if (m.contains(key))
        {
            token = m.value(key).toString().toStdString();
            break;
        }
    }

    on_activate_(found->room_id, found->event_id, std::move(token));
}
