#pragma once

#include <QCoroTask>
#include <QStringList>
#include <stop_token>

namespace gloriosus {

enum class NativeFileMode { Open, OpenMultiple, Directory, Save };

struct NativeFileDialogOptions {
    NativeFileMode mode = NativeFileMode::Open;
    QString title;
    QStringList name_filters;
    QString suggested_name;
};

// Returns the portal's original local references. An empty list means cancellation.
QCoro::Task<QStringList> select_native_files(NativeFileDialogOptions dialog, std::stop_token stop);
QCoro::Task<QStringList> select_model_files(bool directory, std::stop_token stop);

} // namespace gloriosus
