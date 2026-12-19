#pragma once

#include <QCoroTask>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <stop_token>

namespace gloriosus {

class PortalFilePicker : public QObject {
    Q_OBJECT
    QML_ELEMENT

public:
    using QObject::QObject;
    ~PortalFilePicker() override;

    Q_INVOKABLE void open(const QString &title, const QStringList &name_filters,
                          bool save, const QString &suggested_name);

signals:
    void accepted(const QUrl &file);

private:
    static QCoro::Task<void> choose(QPointer<PortalFilePicker> picker, QString title,
                                    QStringList name_filters, bool save, QString suggested_name,
                                    std::stop_token stop);

    std::stop_source stop_;
    QCoro::Task<void> task_;
    bool pending_ = false;
};

} // namespace gloriosus
