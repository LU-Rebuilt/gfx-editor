// GFX Editor: the texts, pictures and names in LEGO Universe's user interface movies.
//
// Usage: gfx_editor [movie.gfx | folder]

#include "main_window.h"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setOrganizationName("LU-Rebuilt");
    app.setApplicationName("GfxEditor");
    gfx_editor::MainWindow window;
    window.show();
    if (argc > 1) window.open_path(QString::fromLocal8Bit(argv[1]));
    else window.reopen_folder();
    return app.exec();
}
