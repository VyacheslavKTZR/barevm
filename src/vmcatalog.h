#pragma once

#include "vmconfig.h"

#include <QObject>
#include <QList>

// Storage of the virtual machine list: the ~/.local/share/BareVM directory
class VmCatalog : public QObject {
    Q_OBJECT
public:
    explicit VmCatalog(QObject *parent = nullptr);

    const QList<VmConfig> &vms() const { return m_vms; }
    VmConfig *find(const QString &id);
    const VmConfig *find(const QString &id) const;

    void append(const VmConfig &cfg);
    bool update(const VmConfig &cfg);
    bool remove(const QString &id);

    QString dataDir() const;
    QString disksDir() const;
    QString capturesDir() const;

    void load();
    void save() const;

signals:
    void changed();

private:
    QList<VmConfig> m_vms;
};
