// Tests on a movie made here. With a path to a client's res/ui folder, also opens every movie
// there, visits every row and checks that nothing changes.
#include "main_window.h"
#include "sample_game.h"

#include "microsoft/dds/dds_pixels.h"
#include "scaleform/gfx/gfx_reader.h"
#include "scaleform/gfx/gfx_writer.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QDirIterator>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTreeWidget>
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
    // Still under its old name. By the folder's list: to Windows and macOS both names are the same file.
    const QStringList files = QDir(dir.filePath("res/ui")).entryList(QDir::Files);
    CHECK(files.contains("pic_i1.dds") && !files.contains("Pic_I1.dds"));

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

    auto* edit = w.findChild<QPlainTextEdit*>("text");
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

// A square of one color, with its corner at 0, 0
static std::vector<uint8_t> square(uint16_t id, uint8_t r, uint8_t b, int size = 1000) {
    std::string bits;
    auto put = [&](int v, int n) { for (int i = n - 1; i >= 0; --i) bits += (v >> i & 1) ? '1' : '0'; };
    auto align = [&] { while (bits.size() % 8) bits += '0'; };
    put(id & 255, 8); put(id >> 8, 8);
    put(12, 5); put(0, 12); put(size, 12); put(0, 12); put(size, 12); align();  // bounds, in twentieths of a pixel
    put(1, 8); put(0, 8); put(r, 8); put(0, 8); put(b, 8);  // one solid fill
    put(0, 8);                                              // no lines
    put(1, 4); put(0, 4);
    put(0, 1); put(0b00100, 5); put(1, 1);                  // the fill on the right side
    for (auto [vertical, d] : {std::pair{0, size}, {1, size}, {0, -size}, {1, -size}}) {
        put(0b11, 2); put(10, 4); put(0, 1); put(vertical, 1); put(d, 12);
    }
    put(0, 6); align();
    std::vector<uint8_t> out;
    for (size_t i = 0; i < bits.size(); i += 8) out.push_back(static_cast<uint8_t>(std::stoi(bits.substr(i, 8), nullptr, 2)));
    return out;
}

// A red square with a blue one placed over its right half, in the second frame.
static void test_drawing() {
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

// A movie as a picture for a model: a named thing in another color, with another movie in it, gone.
static void test_still_movie() {
    QTemporaryDir dir;
    auto movie = [&](const QString& name, uint8_t red, uint8_t blue) {
        GfxFile f = make_movie();
        f.frame_size = {0, 1000, 0, 1000};
        f.frame_count = 1;
        std::vector<uint8_t> sprite = {30, 0, 1, 0};
        const auto inner = gfx_write_tags({{26, {0x06, 1, 0, 20, 0, 0x00}}, {1, {}}, {0, {}}});
        sprite.insert(sprite.end(), inner.begin(), inner.end());
        const std::vector<uint8_t> place = {0x26, 1, 0, 30, 0, 0x00, 'A', 0};  // with a name
        f.tags = {{2, square(20, red, blue)}, {39, sprite}, {26, place}, {1, {}}, {0, {}}};
        write(dir.filePath(name), bytes(gfx_write(f)));
    };
    movie("one.gfx", 255, 0);
    movie("two.gfx", 0, 255);
    StillMovie m(dir.filePath("one.gfx"));
    CHECK(m.is_open());
    CHECK(m.picture({100, 100}).pixelColor(20, 50) == QColor(255, 0, 0));
    CHECK(m.set_color("A", QColor(0, 200, 0)) && !m.set_color("B", Qt::red) && !m.set_color("A/B", Qt::red));
    CHECK(m.picture({100, 100}).pixelColor(20, 50) == QColor(0, 200, 0));
    StillMovie n(dir.filePath("one.gfx"));
    CHECK(n.load_into("A", dir.filePath("two.gfx")) && !n.load_into("A", dir.filePath("three.gfx")));
    CHECK(n.picture({100, 100}).pixelColor(20, 50) == QColor(0, 0, 255));
    CHECK(n.remove("A") && !n.remove("A"));
    CHECK(n.picture({100, 100}).pixelColor(20, 50).alpha() == 0);
    CHECK(!StillMovie(dir.filePath("three.gfx")).is_open());
}

// A box that keeps its corner when it is stretched, a shadow, and hiding.
static void test_stretched_and_shadow() {
    GfxFile f = make_movie();
    f.frame_size = {0, 2000, 0, 2000};  // 100 pixels
    f.frame_count = 1;
    auto sprite = [](uint16_t id, const std::vector<GfxTag>& tags) {
        std::vector<uint8_t> d = {static_cast<uint8_t>(id), 0, 1, 0};
        const auto inner = gfx_write_tags(tags);
        d.insert(d.end(), inner.begin(), inner.end());
        return GfxTag{39, d};
    };
    // Red, 50 pixels, with a blue corner of 10
    const GfxTag box = sprite(22, {{26, {0x06, 1, 0, 20, 0, 0}}, {26, {0x06, 2, 0, 21, 0, 0}}, {1, {}}, {0, {}}});
    // Its grid: 10 to 40 pixels, as four numbers of 11 bits
    std::string bits = "01011";
    for (int v : {200, 800, 200, 800}) for (int i = 10; i >= 0; --i) bits += (v >> i & 1) ? '1' : '0';
    std::vector<uint8_t> grid = {22, 0};
    while (bits.size() % 8) bits += '0';
    for (size_t i = 0; i < bits.size(); i += 8) grid.push_back(static_cast<uint8_t>(std::stoi(bits.substr(i, 8), nullptr, 2)));
    // Placed twice as large: scales of 19 bits, 2.0 each
    std::string scale = "110011";
    for (int k = 0; k < 2; ++k) for (int i = 18; i >= 0; --i) scale += (131072 >> i & 1) ? '1' : '0';
    scale += "000000";
    std::vector<uint8_t> place = {0x06, 1, 0, 22, 0};
    while (scale.size() % 8) scale += '0';
    for (size_t i = 0; i < scale.size(); i += 8) place.push_back(static_cast<uint8_t>(std::stoi(scale.substr(i, 8), nullptr, 2)));

    QTemporaryDir dir;
    auto show = [&](MovieView& view, Document& d, std::vector<GfxTag> tags) {
        f.tags = std::move(tags);
        write(dir.filePath("s.gfx"), bytes(gfx_write(f)));
        d.open(dir.filePath("s.gfx"));
        for (const auto& p : gfx_scene(d.movie()).problems) CHECK(!p.c_str());
        view.show_document(d, "", false);
    };
    const GfxTag red{2, square(20, 255, 0)}, blue{2, square(21, 0, 255, 200)}, frame{1, {}}, end{0, {}};
    MovieView view;
    Document d;
    show(view, d, {red, blue, box, {78, grid}, {26, place}, frame, end});
    QImage i = view.render({100, 100});
    CHECK(i.pixelColor(5, 5) == QColor(0, 0, 255));
    CHECK(i.pixelColor(14, 14) == QColor(255, 0, 0));  // blue without the grid
    CHECK(i.pixelColor(95, 95) == QColor(255, 0, 0));
    // The list, and what is under the pointer
    const auto layers = view.layers();
    CHECK(layers.size() == 1 && layers[0].what == "Sprite 22" && layers[0].inside.size() == 2);
    CHECK(view.layer_at({5, 5}, {100, 100}) == (LayerPath{1, 2}));
    CHECK(view.layer_at({60, 60}, {100, 100}) == (LayerPath{1, 1}));
    view.set_hidden({{1, 2}});
    CHECK(view.render({100, 100}).pixelColor(5, 5) == QColor(255, 0, 0));
    CHECK(view.layer_at({5, 5}, {100, 100}) == (LayerPath{1, 1}));

    // A black shadow 10 pixels to the right, not blurred
    const std::vector<uint8_t> shadowed = {0x02, 0x01, 1, 0, 20, 0, 1, 0, 0, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0,
                                           0, 0, 0, 0, 0, 0, 10, 0, 0, 1, 0x21};
    show(view, d, {{9, {255, 255, 255}}, red, {70, shadowed}, frame, end});
    i = view.render({100, 100});
    CHECK(i.pixelColor(45, 25) == QColor(255, 0, 0));
    CHECK(i.pixelColor(55, 25) == QColor(0, 0, 0));
    CHECK(i.pixelColor(65, 25) == QColor(255, 255, 255));
}

// The movie runs in a player: what a script makes is drawn, under the mouse too
static void test_running() {
    QTemporaryDir dir;
    GfxFile f;
    f.swf_version = 8;
    f.frame_rate = 30 * 256;
    f.frame_count = 1;
    f.frame_size = {0, 2000, 0, 2000};
    GfxTag background, show, end;
    background.type = 9;
    background.data = {0, 0, 255};
    show.type = 1;
    f.tags = {background, show, end};
    const auto bytes = gfx_write(f);
    const QString path = dir.filePath("run.gfx");
    write(path, QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())));
    MainWindow w;
    w.document().open(path);
    MovieView* view = w.view();
    auto* on = [&] { for (auto* c : w.findChildren<QCheckBox*>()) if (c->text() == "Run scripts") return c; return static_cast<QCheckBox*>(nullptr); }();
    CHECK(on && !view->running());
    if (!on) return;
    on->setChecked(true);
    CHECK(view->running() && view->player());
    QLineEdit* tell = nullptr;
    for (auto* e : w.findChildren<QLineEdit*>()) if (e->placeholderText().startsWith("Tell the movie")) tell = e;
    CHECK(tell);
    auto say = [&](const QString& line) { tell->setText(line); emit tell->returnPressed(); return tell->text().isEmpty(); };
    for (const char* line : {"createEmptyMovieClip('box', 5)", "box.beginFill(0xFF0000)", "box.moveTo(10, 10)", "box.lineTo(50, 10)", "box.lineTo(50, 50)", "box.lineTo(10, 50)", "box.endFill()"}) CHECK(say(line));
    CHECK(!say("box.lineTo(10"));
    for (auto* c : w.findChildren<QComboBox*>()) if (c->itemText(0).startsWith("What the game")) CHECK(c->count() == 1);  // this movie has no functions
    CHECK(view->render({100, 100}).pixelColor(30, 30) == QColor(255, 0, 0) && view->render({100, 100}).pixelColor(70, 30) == QColor(0, 0, 255));
    CHECK(say("box._x = 40") && view->render({100, 100}).pixelColor(70, 30) == QColor(255, 0, 0) && view->render({100, 100}).pixelColor(20, 30) == QColor(0, 0, 255));
    CHECK(say("box._alpha = 0") && view->render({100, 100}).pixelColor(70, 30) == QColor(0, 0, 255));
    CHECK(say("box._alpha = 100") && say("createEmptyMovieClip('hole', 6)"));
    for (const char* line : {"hole.beginFill(0)", "hole.moveTo(60, 0)", "hole.lineTo(100, 0)", "hole.lineTo(100, 100)", "hole.lineTo(60, 100)", "hole.endFill()", "box.setMask(hole)"}) CHECK(say(line));
    CHECK(view->render({100, 100}).pixelColor(55, 30) == QColor(0, 0, 255) && view->render({100, 100}).pixelColor(70, 30) == QColor(255, 0, 0));
    CHECK(say("createTextField('title', 7, 0, 60, 100, 30)") && say("title.text = 'Hello'"));
    const auto layers = view->layers();
    CHECK(layers.size() == 3 && layers.back().what.contains("Hello") && layers.front().name == "box");
    view->step();
    CHECK(view->player()->frames_run() == 1);
    on->setChecked(false);
    CHECK(!view->running() && view->layers().empty() && view->render({100, 100}).pixelColor(70, 30) == QColor(0, 0, 255));
    CHECK(!w.document().is_modified());
}

static void test_code() {
    GfxFile f = make_movie();
    f.tags = {{12, {7, 0}}, {1, {}}, {12, {0x96, 4, 0, 0, 'h', 'i', 0, 0x26, 0}}, {1, {}}, {0, {}}};
    QTemporaryDir dir;
    write(dir.filePath("c.gfx"), bytes(gfx_write(f)));
    Document d;
    d.open(dir.filePath("c.gfx"));
    CodeView view(d);
    view.show();
    CHECK(view.titles() == (QStringList{"Movie, frame 1", "Movie, frame 2"}));
    CHECK(view.shown() == "stop();\n");
    view.show_script(1);
    CHECK(view.shown() == "trace(\"hi\");\n");
    view.find("STOP");
    CHECK(view.titles() == QStringList{"Movie, frame 1"});
    CHECK(view.shown() == "stop();\n");
    view.find("nowhere");
    CHECK(view.titles().isEmpty() && view.shown().isEmpty());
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
        // With its scripts: it runs, and the movie stays as it is
        w.view()->set_running(true);
        for (int i = 0; i < 3; ++i) w.view()->step();
        if (movies % 10 == 0) w.view()->render({200, 150});
        for (const auto& line : w.view()->player() ? w.view()->player()->log() : std::vector<std::string>{"it does not run"})
            if (line.find("stopped") != std::string::npos || line.find("255 calls") != std::string::npos || line.find("unknown") != std::string::npos || line.find("not run") != std::string::npos) { std::printf("%s: %s\n", qPrintable(path), line.c_str()); ++failures; }
        w.view()->set_running(false);
        if (bytes(gfx_write(w.document().movie())) != read(path)) { std::printf("changed by running: %s\n", qPrintable(path)); ++failures; }
        texts += static_cast<int>(w.document().content().texts.size());
        for (const auto& i : w.document().content().images) {
            ++pictures;
            missing += w.document().image_path(i.value.file).isEmpty();
        }
    }
    std::printf("%d movies, %d texts, %d pictures (%d not there)\n", movies, texts, pictures, missing);

    // The game's whole interface, with its windows and a backpack
    const QString hud = QDir(folder).filePath("ingame/hud.gfx");
    if (!QFile::exists(hud)) return;
    w.open_path(hud);
    MovieView* view = w.view();
    view->set_running(true);
    CHECK(view->game_states().contains("gameplay") && view->game_states().size() > 20);
    for (int i = 0; i < 40; ++i) view->step();
    CHECK(view->messages().size() > 100);
    GfxPlayer* player = view->player();
    CHECK(player->text_of(player->get("staticLayer.StatusBarMC.mcStatusBar.txtName.text")) == "Builder");
    CHECK(player->text_of(player->get("windowLayer.BackpackMC._visible")) == "false");  // until it is wanted
    player->run_line("_global.sendUIMessage('ToggleBackpack', {visible: true, tabName: 'my_stuff'})");
    for (int i = 0; i < 60; ++i) view->step();
    int items = 0;
    const GfxValue grid = player->get("windowLayer.BackpackMC.inventoryWindow.my_stuff_itemContainer.container.grid");
    for (const std::string& name : player->members(grid))
        if (const GfxValue slot = player->member(grid, name); name.starts_with("slot") && player->text_of(player->member(slot, "_visible")) == "true") ++items;
    CHECK(player->text_of(player->get("windowLayer.BackpackMC._visible")) == "true");
    std::printf("%zu messages, %d items in the backpack\n", view->messages().size(), items);
    CHECK(items == 13);
    view->set_game_state("vendor");
    for (int i = 0; i < 20; ++i) view->step();
    CHECK(view->running() && view->player()->text_of(view->player()->get("windowLayer.VendorWindowMC")) != "undefined");
    view->set_running(false);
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

// The same after a number of frames with their scripts, and what they said: --play OUT FRAMES MOVIE...
static int play(int argc, char** argv) {
    for (int i = 4; i < argc; ++i) {
        Document d;
        d.open(argv[i]);
        MovieView view;
        view.show_document(d, d.languages().empty() ? "" : d.languages().front(), false);
        view.set_game(std::make_shared<SampleGame>());
        view.set_running(true);
        for (int f = 0; f < 10; ++f) view.step();
        // GFX_TELL: lines to tell it, one after the other
        for (const QByteArray& line : qgetenv("GFX_TELL").split('\n'))
            if (view.player() && !line.isEmpty())
                try { view.player()->run_line(line.toStdString()); } catch (const std::exception& e) { std::printf("  %s: %s\n", line.constData(), e.what()); }
        for (int f = QByteArray(argv[3]).toInt(); f > 0 && view.running(); --f) view.step();
        // GFX_TREE: a thing whose inside is listed
        if (const QByteArray of = qgetenv("GFX_TREE"); view.player() && !of.isEmpty()) {
            const auto list = [&](const auto& self, const GfxNode& n, int d) -> void {
                std::printf("%*s%s @%d id %d frame %zu  %.1f,%.1f  x%.2f,%.2f%s%s%s%s%s\n", d * 2, "", n.name.c_str(), n.depth, n.id, n.frame + 1, n.x, n.y, n.x_scale, n.y_scale, n.visible ? "" : " hidden",
                            n.is_mask ? " is a mask" : "", n.mask ? " masked" : "", n.placement.clip ? " clips" : "", (n.picture.empty() ? n.pictures.empty() ? std::string() : " fills with " + n.pictures[0] : " picture " + n.picture).c_str());
                for (const auto& [depth, c] : n.children) self(self, *c, d + 1);
            };
            const GfxNode* at = &view.player()->root();
            for (const QByteArray& part : of.split('.'))
                for (const auto& [depth, c] : at->children) if (c->name == part.toStdString()) { at = c.get(); break; }
            list(list, *at, 1);
        }
        view.render({1000, 750}).save(QString("%1/%2.run.png").arg(argv[2], QFileInfo(argv[i]).completeBaseName()));
        std::printf("%s: missing: %s\n", argv[i], qPrintable(view.missing().join(", ")));
        if (view.player()) for (const auto& line : view.player()->log()) std::printf("  %s\n", line.substr(0, 160).c_str());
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
    if (argc > 4 && QByteArray(argv[1]) == "--play") return play(argc, argv);
    if (argc > 3 && QByteArray(argv[1]) == "--window") {  // a picture of the window with a movie: --window OUT MOVIE [TAB [FIND]]
        MainWindow w;
        w.resize(1300, 800);
        w.open_path(argv[3]);
        w.show();
        auto* tree = w.findChildren<QTreeWidget*>().front();
        for (auto* t : w.findChildren<QTreeWidget*>()) if (t->headerItem()->text(0) == "Layer") tree = t;
        if (auto* top = tree->topLevelItem(0)) { top->setExpanded(true); tree->setCurrentItem(top->childCount() ? top->child(0) : top); }
        if (const QByteArray tell = qgetenv("GFX_TELL"); !tell.isEmpty()) {  // with its scripts, told this
            for (auto* c : w.findChildren<QCheckBox*>()) if (c->text() == "Run scripts") c->setChecked(true);
            for (int i = 0; i < 10; ++i) w.view()->step();
            for (auto* e : w.findChildren<QLineEdit*>())
                if (e->placeholderText().startsWith("Tell the movie"))
                    for (const QByteArray& line : tell.split('\n')) { e->setText(line); emit e->returnPressed(); }
            for (int i = 0; i < 30; ++i) w.view()->step();
        }
        if (argc > 4) w.findChild<QTabWidget*>()->setCurrentIndex(QByteArray(argv[4]).toInt());  // and a tab
        if (argc > 5) w.findChild<CodeView*>()->find(argv[5]);
        QApplication::processEvents();
        return w.grab().save(argv[2]) ? 0 : 1;
    }
    test_document();
    test_window();
    test_drawing();
    test_still_movie();
    test_stretched_and_shadow();
    test_running();
    test_code();
    if (argc > 1) test_client(argv[1]);
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
