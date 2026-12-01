#pragma once

#include <QString>

// Writes a result file without truncating the previous one if the write fails.
// QSaveFile with direct-write fallback off refuses a folder it cannot stage a
// temp file in, instead of emptying the destination and rewriting it in place.
bool writeResultFile(const QString &path, const QByteArray &bytes, QString *error);
