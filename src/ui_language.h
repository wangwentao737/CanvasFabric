#pragma once

#include <QString>
#include <QLocale>

class QApplication;

namespace canvasfabric {

void initializeUiLanguage(QApplication &app);
void initializeUiLanguage(QApplication &app, QLocale::Language language);
QString uiText(const char *source);

} // namespace canvasfabric
