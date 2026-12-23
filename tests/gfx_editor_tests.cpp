// Tests on a movie made here. With a path to a client's res/ui folder, also opens every movie
// there, visits every row and checks that nothing changes.
#include "main_window.h"

#include "microsoft/dds/dds_pixels.h"
#include "scaleform/gfx/gfx_reader.h"
#include "scaleform/gfx/gfx_writer.h"

#include <QApplication>
#include <QDirIterator>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>

using namespace lu::assets;
using namespace gfx_editor;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static QByteArray read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
static void write(const QString& path, const QByteArray& data) {
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(data);
}
static QByteArray bytes(const std::vector<uint8_t>& v) { return {reinterpret_cast<const char*>(v.data()), static_cast<qsizetype>(v.size())}; }

static GfxFile make_movie() {
    GfxFile f;
    f.swf_version = 10;
    f.frame_size = {0, 20000, 0, 10000};
    f.frame_rate = 30 << 8;
    f.frame_count = 1;
    GfxImage image;
    image.id = 1;
    image.width = 4;
    image.height = 2;
    image.export_name = "pic";
    image.file = "Pic_I1.dds";
    GfxEditText text;
    text.id = 2;
    text.bounds = {0, 100, 0, 100};
    text.flags = GfxEditText::Html;
    text.font = 1;
    text.height = 240;
    text.color = {1, 2, 3, 255};
    text.text = "<p>%[UI_HI] a\xC2\xA0" "b\r</p>";  // a no-break space and an old line end
    GfxAssets names;
    names.names = {{2, "greeting"}};
    const std::vector<uint8_t> script = {0x88, 5, 0, 1, 0, 'a', 'b', 0, 0x96, 2, 0, 8, 0, 0};
    f.tags = {{1001, gfx_encode(image)}, {37, gfx_encode(text)}, {56, gfx_encode(names)}, {12, script}, {1, {}}, {0, {}}};
    return f;
}

static void test_document() {
    QTemporaryDir dir;
    QDir(dir.path()).mkpath("res/ui");
    QDir(dir.path()).mkpath("locale");
    const QString movie = dir.filePath("res/ui/test.gfx"), locale = dir.filePath("locale/locale.xml"), dds = dir.filePath("res/ui/pic_i1.dds");
    const QByteArray original = bytes(gfx_write(make_movie()));
    write(movie, original);
    const QByteArray xml = "<localization>\n    <locales>\n        <locale>en_US</locale>\n    </locales>\n    <phrases count=\"1\">\n"
                           "        <phrase id=\"UI_HI\">\n            <translation locale=\"en_US\">Hello</translation>\n        </phrase>\n"
                           "    </phrases>\n</localization>\n";
    write(locale, xml);
    const std::vector<uint8_t> pixels(4 * 2 * 4, 200);
    write(dds, bytes(dds_encode_rgba(4, 2, pixels)));

    Document d;
    d.open(movie);
    CHECK(d.locale_path() == QDir(dir.path()).filePath("locale/locale.xml"));
    CHECK(d.content().texts.size() == 1 && d.content().images.size() == 1);
    CHECK(d.name_of(2) == "greeting");
    CHECK(d.resolved("%[UI_HI], %[UI_NO]!") == "Hello, %[UI_NO]!");
    CHECK(d.image("Pic_I1.dds").size() == QSize(4, 2));  // another case than the file

    GfxEditText t = d.content().texts[0].value;
    t.text = "new";
    d.set_text(0, t);
    d.set_script_string(0, 0, "longer than before");
    d.set_phrase("UI_HI", "en_US", "Hi");
    CHECK(d.is_modified());
    CHECK(read(movie) == original && read(locale) == xml);
    d.save();
    CHECK(!d.is_modified());
    CHECK(read(dir.filePath("res/ui/test.before-edits.gfx")) == original);
    CHECK(read(dir.filePath("locale/locale.before-edits.xml")) == xml);
    Document again;
    again.open(movie);
    CHECK(again.content().texts[0].value.text == "new");
    CHECK(again.content().scripts[0].value.pool[0] == "longer than before");
    CHECK(again.phrase("UI_HI") == "Hi");
    while (d.undo().canUndo()) d.undo().undo();
    d.save();
    CHECK(read(movie) == original);
    CHECK(read(locale) == xml);

    QImage picture(10, 6, QImage::Format_ARGB32);
    picture.fill(QColor(10, 20, 30, 40));
    d.replace_image("Pic_I1.dds", picture);
    CHECK(d.image("Pic_I1.dds").pixelColor(9, 5) == QColor(10, 20, 30, 40));
    CHECK(QFile::exists(dir.filePath("res/ui/pic_i1.before-edits.dds")));
    CHECK(!QFile::exists(dir.filePath("res/ui/Pic_I1.dds")));

    try { d.open(locale); CHECK(false); } catch (const std::exception&) {}
    CHECK(d.path() == movie);
}

// Going through every row, with nothing typed, changes nothing.
static void visit(MainWindow& w) {
    for (auto* t : w.findChildren<QTableWidget*>())
        for (int r = 0; r < std::min(t->rowCount(), 60); ++r) {
            t->selectRow(r);
            for (auto* e : w.findChildren<QLineEdit*>()) emit e->editingFinished();
            QFocusEvent out(QEvent::FocusOut);
            for (auto* e : w.findChildren<QPlainTextEdit*>()) QApplication::sendEvent(e, &out);
        }
}

static void test_window() {
    QTemporaryDir dir;
    const QString movie = dir.filePath("test.gfx");
    const QByteArray original = bytes(gfx_write(make_movie()));
    write(movie, original);
    MainWindow w;
    w.open_path(movie);
    CHECK(w.document().is_open());
    visit(w);
    CHECK(!w.document().is_modified());

    auto* edit = w.findChild<QPlainTextEdit*>();
    edit->moveCursor(QTextCursor::End);
    edit->insertPlainText("!");
    QFocusEvent out(QEvent::FocusOut);
    QApplication::sendEvent(edit, &out);
    CHECK(w.document().content().texts[0].value.text == "<p>%[UI_HI] a\xC2\xA0" "b\r</p>!");
    QApplication::processEvents();
    w.document().undo().undo();
    QApplication::processEvents();
    CHECK(!w.document().is_modified());
    CHECK(gfx_write(w.document().movie()) == gfx_write(make_movie()));
}

// A red square with a blue one placed over its right half, in the second frame.
static void test_drawing() {
    auto square = [](uint16_t id, uint8_t r, uint8_t b) {
        std::string bits;
        auto put = [&](int v, int n) { for (int i = n - 1; i >= 0; --i) bits += (v >> i & 1) ? '1' : '0'; };
        auto align = [&] { while (bits.size() % 8) bits += '0'; };
        put(id & 255, 8); put(id >> 8, 8);
        put(12, 5); put(0, 12); put(1000, 12); put(0, 12); put(1000, 12); align();  // bounds: 50 pixels
        put(1, 8); put(0, 8); put(r, 8); put(0, 8); put(b, 8);  // one solid fill
        put(0, 8);                                              // no lines
        put(1, 4); put(0, 4);
        put(0, 1); put(0b00100, 5); put(1, 1);                  // the fill on the right side
        for (auto [vertical, d] : {std::pair{0, 1000}, {1, 1000}, {0, -1000}, {1, -1000}}) {
            put(0b11, 2); put(10, 4); put(0, 1); put(vertical, 1); put(d, 12);
        }
        put(0, 6); align();
        std::vector<uint8_t> out;
        for (size_t i = 0; i < bits.size(); i += 8) out.push_back(static_cast<uint8_t>(std::stoi(bits.substr(i, 8), nullptr, 2)));
        return out;
    };
    GfxFile f = make_movie();
    f.frame_size = {0, 1000, 0, 1000};
    f.frame_count = 2;
    // PlaceObject2: character, matrix with a translation of 25 pixels
    const std::vector<uint8_t> first = {0x06, 1, 0, 20, 0, 0x00}, second = {0x06, 2, 0, 21, 0, 0b00010100, 0b11111010, 0b00000000, 0b00000000};
    f.tags = {{2, square(20, 255, 0)}, {2, square(21, 0, 255)}, {26, first}, {1, {}}, {26, second}, {1, {}}, {0, {}}};
    QTemporaryDir dir;
    write(dir.filePath("d.gfx"), bytes(gfx_write(f)));
    Document d;
    d.open(dir.filePath("d.gfx"));
    const GfxScene s = gfx_scene(d.movie());
    CHECK(s.problems.empty());
    for (const auto& p : s.problems) std::printf("%s\n", p.c_str());
    CHECK(s.root.frames.size() == 2);
    MovieView view;
    view.show_document(d, "", false);
    QImage i = view.render({100, 100});
    CHECK(i.pixelColor(20, 50) == QColor(255, 0, 0));
    CHECK(i.pixelColor(80, 50) == QColor(255, 0, 0));
    view.set_frame(1);
    i = view.render({100, 100});
    CHECK(i.pixelColor(20, 50) == QColor(255, 0, 0));
    CHECK(i.pixelColor(80, 50) == QColor(0, 0, 255));
    view.set_frame(0);
    CHECK(view.render({100, 100}).pixelColor(80, 50) == QColor(255, 0, 0));
}

static void test_client(const QString& folder) {
    int movies = 0, texts = 0, pictures = 0, missing = 0;
    MainWindow w;
    for (QDirIterator it(folder, {"*.gfx"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QString path = it.next();
        w.open_path(path);
        if (w.document().path() != path) { std::printf("not opened: %s\n", qPrintable(path)); ++failures; continue; }
        if (movies++ % 10 == 0) visit(w);
        if (w.document().is_modified()) { std::printf("changed by looking: %s\n", qPrintable(path)); ++failures; w.document().undo().setClean(); }
        if (bytes(gfx_write(w.document().movie())) != read(path)) { std::printf("not the same: %s\n", qPrintable(path)); ++failures; }
        texts += static_cast<int>(w.document().content().texts.size());
        for (const auto& i : w.document().content().images) {
            ++pictures;
            missing += w.document().image_path(i.value.file).isEmpty();
        }
    }
    std::printf("%d movies, %d texts, %d pictures (%d not there)\n", movies, texts, pictures, missing);
}

// Pictures of some movies: gfx_editor_tests --draw OUT MOVIE...
static int draw(int argc, char** argv) {
    for (int i = 3; i < argc; ++i) {
        Document d;
        d.open(argv[i]);
        MovieView view;
        view.show_document(d, d.languages().empty() ? "" : d.languages().front(), false);
        view.set_frame(view.frame_count() - 1);
        view.render({1000, 750}).save(QString("%1/%2.png").arg(argv[2], QFileInfo(argv[i]).completeBaseName()));
        std::printf("%s: %zu frames, missing: %s\n", argv[i], view.frame_count(), qPrintable(view.missing().join(", ")));
    }
    return 0;
}

int main(int argc, char** argv) {
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QApplication app(argc, argv);
    app.setOrganizationName("LU-Rebuilt");
    app.setApplicationName("GfxEditorTests");
    if (argc > 3 && QByteArray(argv[1]) == "--draw") return draw(argc, argv);
    test_document();
    test_window();
    test_drawing();
    if (argc > 1) test_client(argv[1]);
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
