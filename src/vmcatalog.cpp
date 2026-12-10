#include "vmcatalog.h"
#include "qemurunner.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
const char kFileName[] = "vms.json";
} // namespace

VmCatalog::VmCatalog(QObject *parent)
    : QObject(parent)
{
}

QString VmCatalog::dataDir() const
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir;
}

QString VmCatalog::disksDir() const
{
    const QString dir = dataDir() + QStringLiteral("/disks");
    QDir().mkpath(dir);
    return dir;
}

QString VmCatalog::capturesDir() const
{
    const QString dir = dataDir() + QStringLiteral("/captures");
    QDir().mkpath(dir);
    return dir;
}

VmConfig *VmCatalog::find(const QString &id)
{
    for (VmConfig &c : m_vms)
        if (c.id == id)
            return &c;
    return nullptr;
}

const VmConfig *VmCatalog::find(const QString &id) const
{
    for (const VmConfig &c : m_vms)
        if (c.id == id)
            return &c;
    return nullptr;
}

void VmCatalog::append(const VmConfig &cfg)
{
    m_vms.append(cfg);
    save();
    emit changed();
}

bool VmCatalog::update(const VmConfig &cfg)
{
    for (VmConfig &c : m_vms) {
        if (c.id == cfg.id) {
            c = cfg;
            save();
            emit changed();
            return true;
        }
    }
    return false;
}

bool VmCatalog::remove(const QString &id)
{
    for (int i = 0; i < m_vms.size(); ++i) {
        if (m_vms.at(i).id == id) {
            m_vms.removeAt(i);
            save();
            emit changed();
            return true;
        }
    }
    return false;
}

void VmCatalog::load()
{
    m_vms.clear();
    QFile f(dataDir() + QLatin1Char('/') + kFileName);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return;
    const QJsonArray arr = doc.object().value(QStringLiteral("machines")).toArray();
    for (const QJsonValue &v : arr) {
        VmConfig c = VmConfig::fromJson(v.toObject());
        // Migrate configs written with the old "tablet" default: a legacy
        // guest (DOS, TempleOS, old Windows) has no USB stack, so usb-tablet
        // leaves it without a usable pointer — fall back to PS/2.
        if (c.pointing == QLatin1String("tablet") && QemuRunner::isLegacyGuest(c))
            c.pointing = QStringLiteral("auto");
        if (!c.id.isEmpty() && !c.name.isEmpty())
            m_vms.append(c);
    }
}

void VmCatalog::save() const
{
    QJsonArray arr;
    for (const VmConfig &c : m_vms)
        arr.append(c.toJson());
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("machines"), arr);

    // QSaveFile writes to a temporary file and renames it into place on
    // commit(), so a crash or full disk mid-write cannot truncate the existing
    // configuration the way a plain open(Truncate) would.
    QSaveFile f(dataDir() + QLatin1Char('/') + kFileName);
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    f.commit();
}
