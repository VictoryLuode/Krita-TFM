#pragma once

#include <QObject>
#include <QVariant>

class QFileSystemWatcher;
class QTimer;

class TfmPlugin : public QObject
{
    Q_OBJECT
public:
    TfmPlugin(QObject *parent, const QVariantList &);

private:
    static void syncFilters();
    static void watchSettings();
};
