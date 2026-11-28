#ifndef ICONHELPER_HPP
#define ICONHELPER_HPP

#include <QIcon>
#include <QString>

namespace openck {

/// Crisp, theme-aware monochrome vector icon factory for toolbars, docks, and menus.
/// Renders HiDPI-aware vector strokes via QIconEngine so icons stay sharp at any DPI
/// and automatically adapt to Dark and Light themes without external DLL dependencies.
class IconHelper
{
public:
    static QIcon icon(const QString& name);
};

} // namespace openck

#endif // ICONHELPER_HPP
