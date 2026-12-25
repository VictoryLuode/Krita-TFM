#pragma once

#include <QString>
#include <klocalizedstring.h>

namespace tfm {
// Krita's own catalogs do not include plugin-specific controls.
inline QString uiText(const QString &localized, const char *chinese)
{
    const auto language = KLocalizedString::languages().value(0);
    return language.startsWith(QStringLiteral("zh")) ? QString::fromUtf8(chinese) : localized;
}
}
