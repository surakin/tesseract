#include "LinuxScreenLockQt.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QVariant>

namespace qt6
{

namespace
{
constexpr const char* kService = tesseract::screenlock::kLogindService;
constexpr const char* kSessIf = tesseract::screenlock::kSessionIface;
constexpr const char* kSessObj = tesseract::screenlock::kSessionPath;
} // namespace

LinuxScreenLockQt::LinuxScreenLockQt()
{
    refresh_locked_hint();
}

void LinuxScreenLockQt::refresh_locked_hint() const
{
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected())
    {
        return;
    }
    auto get = QDBusMessage::createMethodCall(kService, kSessObj, "org.freedesktop.DBus.Properties",
                                              "Get");
    get << QString::fromLatin1(kSessIf) << QStringLiteral("LockedHint");
    QDBusReply<QVariant> r = bus.call(get, QDBus::Block, 500);
    if (r.isValid())
    {
        state_.set_initial(r.value().toBool());
    }
}

} // namespace qt6
