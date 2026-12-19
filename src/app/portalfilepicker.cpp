#include "portalfilepicker.h"

#include "native_file_dialog.h"
#include "statusmessages.h"

#include <gloriosus/logging.h>

#include <exception>
#include <utility>

namespace gloriosus {

PortalFilePicker::~PortalFilePicker()
{
    stop_.request_stop();
}

void PortalFilePicker::open(const QString &title, const QStringList &name_filters,
                            bool save, const QString &suggested_name)
{
    if (pending_)
        return;
    pending_ = true;
    task_ = choose(this, title, name_filters, save, suggested_name, stop_.get_token());
}

QCoro::Task<void> PortalFilePicker::choose(QPointer<PortalFilePicker> picker, QString title,
                                          QStringList name_filters, bool save, QString suggested_name,
                                          std::stop_token stop)
{
    QStringList paths;
    try {
        NativeFileDialogOptions dialog{
            save ? NativeFileMode::Save : NativeFileMode::Open,
            std::move(title), std::move(name_filters), std::move(suggested_name)
        };
        paths = co_await select_native_files(std::move(dialog), stop);
    } catch (const std::exception &error) {
        if (picker && !stop.stop_requested()) {
            LFLOG_DEBUG << "Native file chooser failed: " << error.what();
            const auto status = showStatus(StatusMessages::Type::Error, QString::fromUtf8(error.what()));
        }
    }

    if (picker && !stop.stop_requested()) {
        picker->pending_ = false;
        if (!paths.isEmpty())
            emit picker->accepted(QUrl::fromLocalFile(paths.front()));
    }
}

} // namespace gloriosus
