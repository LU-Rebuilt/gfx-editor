#include "main_window.h"
#include "sample_game.h"

#include <QCloseEvent>
#include <QColorDialog>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenuBar>
#include <QMenu>
#include <QTreeWidgetItemIterator>
#include <QMessageBox>
#include <QPainter>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

namespace gfx_editor {

using namespace lu::assets;

namespace {

QString q(const std::string& s) { return QString::fromStdString(s); }

QTableWidget* table(const QStringList& headers, int stretch) {
    auto* t = new QTableWidget(0, static_cast<int>(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->hide();
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setAlternatingRowColors(true);
    t->setWordWrap(false);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    t->horizontalHeader()->setSectionResizeMode(stretch, QHeaderView::Stretch);
    return t;
}

void set(QTableWidget* t, int row, int column, const QString& text, bool editable = false) {
    auto* item = new QTableWidgetItem(text);
    if (!editable) item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    t->setItem(row, column, item);
}

// The text of an editor as it was typed. toPlainText() would turn no-break spaces into spaces.
// The line ends are those `before` has.
std::string typed(const QPlainTextEdit* edit, const std::string& before) {
    QString text = edit->document()->toRawText();
    text.replace(QChar(0x2029), '\n').replace(QChar(0x2028), '\n');
    if (before.find("\r\n") != std::string::npos) text.replace("\n", "\r\n");
    else if (before.find('\r') != std::string::npos) text.replace('\n', '\r');
    return text.toStdString();
}

// What a player reads, without the tags of an HTML text.
QString plain(const QString& text, bool html) {
    if (!html) return text.simplified();
    QTextDocument d;
    d.setHtml(text);
    return d.toPlainText().simplified();
}

// Squares behind a picture, so that its clear parts can be seen
QPixmap on_squares(const QImage& picture, QSize room) {
    QSize size = picture.size();
    if (size.width() > room.width() || size.height() > room.height()) size.scale(room, Qt::KeepAspectRatio);
    size = size.expandedTo({1, 1});
    QPixmap out(size);
    QPainter p(&out);
    for (int y = 0; y < size.height(); y += 8)
        for (int x = 0; x < size.width(); x += 8) p.fillRect(x, y, 8, 8, (x / 8 + y / 8) % 2 ? QColor(200, 200, 200) : QColor(240, 240, 240));
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(QRect({0, 0}, size), picture);
    return out;
}

class TextEdit : public QPlainTextEdit {
public:
    std::function<void()> done;
protected:
    void focusOutEvent(QFocusEvent* e) override {
        QPlainTextEdit::focusOutEvent(e);
        done();
    }
};

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    resize(1300, 820);

    auto* left = new QWidget;
    auto* left_layout = new QVBoxLayout(left);
    left_layout->setContentsMargins(0, 0, 0, 0);
    file_filter_ = new QLineEdit;
    file_filter_->setPlaceholderText("Find a movie…");
    file_filter_->setClearButtonEnabled(true);
    files_ = new QListWidget;
    files_->setUniformItemSizes(true);
    left_layout->addWidget(file_filter_);
    left_layout->addWidget(files_);
    connect(file_filter_, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < files_->count(); ++i) files_->item(i)->setHidden(!files_->item(i)->text().contains(text, Qt::CaseInsensitive));
    });
    connect(files_, &QListWidget::itemActivated, this, [this](QListWidgetItem* i) { open_movie(folder_ + "/" + i->text()); });
    connect(files_, &QListWidget::itemClicked, this, [this](QListWidgetItem* i) { open_movie(folder_ + "/" + i->text()); });

    tabs_ = new QTabWidget;
    language_ = new QComboBox;
    language_->setToolTip("Language of the texts from locale.xml");
    language_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    connect(language_, &QComboBox::activated, this, [this] { refresh(); });
    tabs_->setCornerWidget(language_);
    build_view();
    build_texts();
    build_images();
    build_scripts();
    build_names();

    auto* splitter = new QSplitter;
    splitter->addWidget(left);
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({260, 1040});
    setCentralWidget(splitter);

    auto* file = menuBar()->addMenu("&File");
    file->addAction("&Open…", QKeySequence::Open, this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Open a movie", folder_, "Movies (*.gfx *.swf)");
        if (!p.isEmpty()) open_movie(p);
    });
    file->addAction("Open &folder…", this, [this] {
        const QString p = QFileDialog::getExistingDirectory(this, "Folder with movies, such as the client's res/ui", folder_);
        if (!p.isEmpty()) list_folder(p);
    });
    file->addAction("Load &locale.xml…", this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Load the game's texts", doc_.locale_path(), "locale.xml (*.xml)");
        if (!p.isEmpty()) attempt([&] { doc_.load_locale(p); });
    });
    file->addSeparator();
    file->addAction("&Save", QKeySequence::Save, this, &MainWindow::save);
    file->addAction("Save &as…", QKeySequence::SaveAs, this, [this] {
        if (!doc_.is_open()) return;
        const QString p = QFileDialog::getSaveFileName(this, "Save as", doc_.path(), "Movies (*.gfx *.swf)");
        if (!p.isEmpty()) attempt([&] { doc_.save_as(p); });
    });
    file->addSeparator();
    file->addAction("&Quit", QKeySequence::Quit, this, &QWidget::close);
    auto* edit = menuBar()->addMenu("&Edit");
    auto* undo = doc_.undo().createUndoAction(this, "&Undo");
    undo->setShortcut(QKeySequence::Undo);
    auto* redo = doc_.undo().createRedoAction(this, "&Redo");
    redo->setShortcut(QKeySequence::Redo);
    edit->addAction(undo);
    edit->addAction(redo);

    connect(&doc_, &Document::opened, this, &MainWindow::fill);
    // Later: a table may still be finishing the edit.
    auto* later = new QTimer(this);
    later->setSingleShot(true);
    connect(later, &QTimer::timeout, this, &MainWindow::refresh);
    connect(&doc_, &Document::changed, later, qOverload<>(&QTimer::start));
    connect(&doc_.undo(), &QUndoStack::cleanChanged, this, [this](bool clean) { setWindowModified(!clean); });
    statusBar()->showMessage("Open a movie, or a folder such as the client's res/ui.");
    setWindowTitle("GFX Editor");
    fill();
}

// ---- the tabs -----------------------------------------------------------------

static LayerPath path_of(const QTreeWidgetItem* item) {
    LayerPath path;
    for (; item; item = item->parent()) path.insert(path.begin(), item->data(0, Qt::UserRole).toInt());
    return path;
}

void MainWindow::build_view() {
    view_ = new MovieView;
    view_->set_game(std::make_shared<SampleGame>());
    sprites_ = new QComboBox;
    sprites_->setMinimumWidth(260);
    sprites_->setToolTip("The movie, or one of its named sprites");
    play_ = new QPushButton("Play");
    play_->setCheckable(true);
    frames_ = new QSlider(Qt::Horizontal);
    frame_ = new QLabel;
    frame_->setMinimumWidth(170);
    view_note_ = new QLabel;
    view_note_->setWordWrap(true);
    connect(play_, &QPushButton::toggled, this, [this](bool on) {
        play_->setText(on ? "Stop" : "Play");
        view_->set_playing(on);
    });
    connect(frames_, &QSlider::valueChanged, this, [this](int f) { if (!filling_) view_->set_frame(static_cast<size_t>(f)); });
    connect(view_, &MovieView::frame_changed, this, &MainWindow::show_frames);
    connect(sprites_, &QComboBox::activated, this, [this](int i) {
        const QVariant id = sprites_->itemData(i);
        if (scripts_on_->isChecked()) scripts_on_->setChecked(false);  // a sprite alone has no scripts to rely on
        view_->show_sprite(id.isValid() ? std::optional(static_cast<uint16_t>(id.toUInt())) : std::nullopt);
        layers_shown_.clear();
        show_frames();
    });
    scripts_on_ = new QCheckBox("Run scripts");
    scripts_on_->setToolTip("Runs the movie from the start as the game does. The mouse works in it. What it asks the game gets sample answers: a player with a few items.");
    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(2000);
    log_->setPlaceholderText("What the scripts write and what they ask the game");
    tell_ = new QLineEdit;
    tell_->setPlaceholderText("Tell the movie something, as the game would:  title.text = \"Hello\"   or   setText(\"Hello\", 3)   or a name to see its value");
    tell_->setClearButtonEnabled(true);
    connect(tell_, &QLineEdit::returnPressed, this, &MainWindow::tell_movie);
    console_ = new QWidget;
    auto* console_layout = new QVBoxLayout(console_);
    console_layout->setContentsMargins(0, 0, 0, 0);
    console_layout->addWidget(log_);
    can_call_ = new QComboBox;
    can_call_->setMinimumWidth(240);
    can_call_->setToolTip("The functions of this movie. Choosing one puts it in the line, with what it reads; fill in the values and press Enter.");
    connect(can_call_, &QComboBox::activated, this, [this](int i) {
        if (const QString line = can_call_->itemData(i).toString(); !line.isEmpty()) {
            tell_->setText(line);
            tell_->setFocus();
            const qsizetype first = line.indexOf("\"\"");  // the first value to fill in
            if (first >= 0) tell_->setCursorPosition(static_cast<int>(first) + 1);
        }
    });
    auto* line = new QHBoxLayout;
    state_ = new QComboBox;
    state_->setToolTip("The game's state decides which windows are there: in play, at a shop, building and so on");
    connect(state_, &QComboBox::activated, this, [this] {
        view_->set_game_state(state_->currentText());
        for (int i = 0; i < 3; ++i) view_->step();  // until the windows are loaded
        list_functions();
    });
    line->addWidget(state_);
    line->addWidget(can_call_);
    line->addWidget(tell_, 1);
    console_layout->addLayout(line);
    console_->setMaximumHeight(170);
    console_->hide();
    connect(scripts_on_, &QCheckBox::toggled, this, [this](bool on) {
        log_->clear();
        view_->set_running(on);
        if (on && sprites_->currentIndex() > 0) sprites_->setCurrentIndex(0);
        console_->setVisible(on);
        play_->setChecked(on);
        if (on) {
            state_->clear();
            state_->addItems(view_->game_states());
            state_->setCurrentText(q(view_->game_state()));
            state_->setVisible(state_->count() > 0);
            if (state_->count() > 0) for (int i = 0; i < 3; ++i) view_->step();
            list_functions();
        }
        layers_shown_.clear();
        show_frames();
        show_note();
    });
    connect(view_, &MovieView::script_log, this, [this] {
        const auto& lines = view_->player()->log();
        QStringList text;
        for (const auto& l : lines) text << q(l);
        log_->setPlainText(text.mid(std::max<qsizetype>(0, text.size() - 1000)).join("\n"));
        log_->moveCursor(QTextCursor::End);
    });
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(sprites_);
    bottom->addWidget(play_);
    bottom->addWidget(scripts_on_);
    bottom->addWidget(frames_, 1);
    bottom->addWidget(frame_);
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layers_ = new QTreeWidget;
    layers_->setHeaderLabels({"Layer", "What"});
    layers_->setColumnWidth(0, 170);
    layers_->setContextMenuPolicy(Qt::CustomContextMenu);
    layers_->setToolTip("What is on the screen, the topmost first. Untick something to hide it here; the movie itself is not changed.");
    connect(layers_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int) {
        if (filling_) return;
        auto hidden = view_->hidden();
        const LayerPath path = path_of(item);
        if (item->checkState(0) == Qt::Checked) hidden.erase(path);
        else hidden.insert(path);
        view_->set_hidden(std::move(hidden));
    });
    connect(layers_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (!filling_) view_->set_marked(item ? std::optional(path_of(item)) : std::nullopt);
    });
    connect(layers_, &QTreeWidget::customContextMenuRequested, this, [this](QPoint at) {
        auto* item = layers_->itemAt(at);
        if (!item) return;
        const LayerPath path = path_of(item);
        QMenu menu;
        menu.addAction("Show only this", this, [this, path] {
            // Everything beside the way to it
            hide_layers([&](const LayerPath& p) {
                const size_t n = p.size();
                return n <= path.size() && std::equal(p.begin(), p.end() - 1, path.begin()) && p.back() != path[n - 1];
            });
        });
        menu.exec(layers_->viewport()->mapToGlobal(at));
    });
    connect(view_, &MovieView::layer_clicked, this, [this](const LayerPath& path) {
        QTreeWidgetItem* item = nullptr;
        for (int depth : path) {
            QTreeWidgetItem* next = nullptr;
            for (int i = 0; i < (item ? item->childCount() : layers_->topLevelItemCount()) && !next; ++i) {
                auto* c = item ? item->child(i) : layers_->topLevelItem(i);
                if (c->data(0, Qt::UserRole).toInt() == depth) next = c;
            }
            if (!next) break;
            item = next;
        }
        layers_->setCurrentItem(item);
        if (item) layers_->scrollToItem(item);
        else view_->set_marked({});
    });
    auto* show_all = new QPushButton("Show all layers");
    connect(show_all, &QPushButton::clicked, this, [this] { hide_layers([](const LayerPath&) { return false; }); });
    auto* side = new QWidget;
    auto* side_layout = new QVBoxLayout(side);
    side_layout->setContentsMargins(0, 0, 0, 0);
    side_layout->addWidget(layers_, 1);
    side_layout->addWidget(show_all);
    auto* split = new QSplitter;
    split->addWidget(view_);
    split->addWidget(side);
    split->setStretchFactor(0, 1);
    split->setSizes({700, 320});
    layout->addWidget(split, 1);
    layout->addLayout(bottom);
    layout->addWidget(console_);
    layout->addWidget(view_note_);
    tabs_->addTab(page, "Movie");
}

void MainWindow::fill_layers() {
    const auto layers = view_->layers();
    QString text;
    auto write = [&](const auto& self, const std::vector<MovieView::Layer>& list) -> void {
        for (const auto& l : list) {
            text += QString("%1 %2 %3(").arg(l.depth).arg(l.name, l.what);
            self(self, l.inside);
            text += ")";
        }
    };
    write(write, layers);
    if (text == layers_shown_) return;
    layers_shown_ = text;

    const bool was = filling_;
    filling_ = true;
    // What was open and chosen stays so.
    std::set<LayerPath> open;
    const LayerPath current = path_of(layers_->currentItem());
    for (QTreeWidgetItemIterator i(layers_); *i; ++i) if ((*i)->isExpanded()) open.insert(path_of(*i));
    layers_->clear();
    LayerPath path;
    auto add = [&](const auto& self, const std::vector<MovieView::Layer>& list, QTreeWidgetItem* parent) -> void {
        for (auto l = list.rbegin(); l != list.rend(); ++l) {
            path.push_back(l->depth);
            auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(layers_);
            item->setText(0, l->name.isEmpty() ? QString("(%1)").arg(l->depth) : l->name);
            item->setText(1, l->mask ? l->what + ", a mask" : l->what);
            item->setData(0, Qt::UserRole, l->depth);
            item->setCheckState(0, view_->hidden().count(path) ? Qt::Unchecked : Qt::Checked);
            self(self, l->inside, item);
            item->setExpanded(open.count(path) > 0);
            if (path == current) layers_->setCurrentItem(item);
            path.pop_back();
        }
    };
    add(add, layers, nullptr);
    filling_ = was;
}

void MainWindow::hide_layers(const std::function<bool(const LayerPath&)>& hide) {
    std::set<LayerPath> hidden;
    filling_ = true;
    for (QTreeWidgetItemIterator i(layers_); *i; ++i) {
        const LayerPath path = path_of(*i);
        const bool gone = hide(path);
        if (gone) hidden.insert(path);
        (*i)->setCheckState(0, gone ? Qt::Unchecked : Qt::Checked);
    }
    filling_ = false;
    view_->set_hidden(std::move(hidden));
}

void MainWindow::show_frames() {
    fill_layers();
    const bool was = filling_;
    filling_ = true;
    frames_->setRange(0, static_cast<int>(view_->frame_count()) - 1);
    frames_->setValue(static_cast<int>(view_->frame()));
    frames_->setEnabled(view_->frame_count() > 1 && !view_->running());
    // The last label at or before this frame
    QString label;
    if (doc_.is_open() && !sprites_->currentData().isValid())
        for (const auto& l : doc_.content().labels) {
            if (l.path.size() != 1) continue;
            size_t at = 0;
            for (size_t i = 0; i < l.path[0]; ++i) at += doc_.movie().tags[i].type == 1;
            if (at <= view_->frame()) label = q(l.value);
        }
    frame_->setText(QString("Frame %1 of %2 %3").arg(view_->frame() + 1).arg(view_->frame_count()).arg(label));
    filling_ = was;
}

void MainWindow::show_note() {
    const QStringList& missing = view_->missing();
    view_note_->setText((view_->running() ? QString("Scripts are running, with sample answers for what they ask the game. What the game would tell the movie by itself, tell it above.") : QString("Scripts are not run, so a screen that its script fills looks empty here.")) +
                        (missing.isEmpty() ? QString() : " Not found: " + missing.mid(0, 6).join(", ") + (missing.size() > 6 ? ", …" : "")));
}

void MainWindow::list_functions() {
    can_call_->clear();
    can_call_->addItem("What the game can call…");
    if (!view_->player()) return;
    for (const auto& f : view_->player()->functions()) {
        QStringList values;
        for (size_t i = 0; i < f.parameters.size(); ++i) {
            QStringList members;
            if (i == 0) for (const auto& m : f.members) members << q(m) + ": \"\"";
            values << (members.isEmpty() ? QString("\"\"") : "{" + members.join(", ") + "}");
        }
        QStringList names;
        for (const auto& p : f.parameters) names << q(p);
        can_call_->addItem(q(f.name) + "(" + names.join(", ") + ")", q(f.name) + "(" + values.join(", ") + ")");
    }
    for (const auto& m : view_->messages()) {
        QStringList members;
        for (const auto& x : m.members) members << q(x) + (x == "visible" ? ": true" : ": \"\"");
        // Windows that open and close do it by "visible", also where the script hides that
        if (members.isEmpty() && m.name.starts_with("Toggle")) members << "visible: true";
        can_call_->addItem("Message " + q(m.name), "_global.sendUIMessage(\"" + q(m.name) + "\", {" + members.join(", ") + "})");
    }
}

void MainWindow::tell_movie() {
    GfxPlayer* player = view_->player();
    if (!player || tell_->text().trimmed().isEmpty()) return;
    try {
        const GfxValue v = player->run_line(tell_->text().toStdString());
        const QString answer = q(player->text_of(v));
        view_->refresh();
        log_->appendPlainText("> " + tell_->text() + "\n" + answer);
        tell_->clear();
    } catch (const std::exception& e) {
        log_->appendPlainText("> " + tell_->text() + "\n⚠ " + q(e.what()));
    }
}

void MainWindow::build_texts() {
    texts_ = table({"ID", "Name", "Text", "Variable"}, 2);
    connect(texts_, &QTableWidget::itemSelectionChanged, this, &MainWindow::show_text);

    auto* edit = new TextEdit;
    edit->done = [this] { commit_text(); };
    text_ = edit;
    text_->setObjectName("text");
    text_->setTabChangesFocus(true);
    preview_ = new QTextBrowser;
    phrases_ = table({"Phrase in locale.xml", "Text"}, 1);
    phrases_->setToolTip("\"%[NAME]\" in a text stands for a phrase of locale.xml. Double-click its text to change it.");
    connect(phrases_, &QTableWidget::cellChanged, this, [this](int row, int column) {
        if (filling_ || column != 1) return;
        const std::string id = phrases_->item(row, 0)->text().toStdString(), text = phrases_->item(row, 1)->text().toStdString();
        if (!attempt([&] { doc_.set_phrase(id, language_->currentText().toStdString(), text); })) QTimer::singleShot(0, this, &MainWindow::refresh);
    });
    variable_ = new QLineEdit;
    variable_->setToolTip("The script variable the field shows");
    height_ = new QLineEdit;
    height_->setMaximumWidth(80);
    color_ = new QPushButton;
    color_->setMaximumWidth(120);
    align_ = new QComboBox;
    align_->addItems({"left", "right", "center", "justify"});
    multiline_ = new QCheckBox("Several lines");
    wrap_ = new QCheckBox("Wrap words");
    html_ = new QCheckBox("HTML");
    for (auto* e : {variable_, height_}) connect(e, &QLineEdit::editingFinished, this, &MainWindow::commit_text);
    for (auto* b : {multiline_, wrap_, html_}) connect(b, &QCheckBox::clicked, this, &MainWindow::commit_text);
    connect(align_, &QComboBox::activated, this, &MainWindow::commit_text);
    connect(color_, &QPushButton::clicked, this, [this] {
        const int i = text_index();
        if (i < 0) return;
        GfxEditText t = doc_.content().texts[static_cast<size_t>(i)].value;
        const auto c = t.color.value_or(std::array<uint8_t, 4>{0, 0, 0, 255});
        const QColor chosen = QColorDialog::getColor(QColor(c[0], c[1], c[2], c[3]), this, "Color", QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) return;
        t.color = {static_cast<uint8_t>(chosen.red()), static_cast<uint8_t>(chosen.green()), static_cast<uint8_t>(chosen.blue()),
                   static_cast<uint8_t>(chosen.alpha())};
        attempt([&] { doc_.set_text(static_cast<size_t>(i), t); });
    });

    auto* style = new QHBoxLayout;
    style->addWidget(new QLabel("Font size"));
    style->addWidget(height_);
    style->addWidget(new QLabel("Color"));
    style->addWidget(color_);
    style->addWidget(new QLabel("Align"));
    style->addWidget(align_);
    for (auto* b : {multiline_, wrap_, html_}) style->addWidget(b);
    style->addStretch();
    auto* details = new QWidget;
    auto* form = new QFormLayout(details);
    form->addRow("Text", text_);
    form->addRow("Shown as", preview_);
    form->addRow("Phrases", phrases_);
    form->addRow("Variable", variable_);
    form->addRow("", style);
    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->addWidget(texts_);
    splitter->addWidget(details);
    splitter->setSizes({330, 420});
    tabs_->addTab(splitter, "Texts");
}

void MainWindow::build_images() {
    images_ = table({"ID", "Name", "File", "Size in the movie", "Size of the file"}, 2);
    for (int c : {3, 4}) images_->setColumnWidth(c, 130);
    connect(images_, &QTableWidget::itemSelectionChanged, this, &MainWindow::show_image);
    image_ = new QLabel;
    image_->setAlignment(Qt::AlignCenter);
    image_->setMinimumSize(320, 320);
    image_info_ = new QLabel;
    image_info_->setWordWrap(true);
    auto button = [this](const QString& text, const QString& tip, const std::function<void(size_t, const GfxImage&)>& action) {
        auto* b = new QPushButton(text);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, [this, action] {
            const int i = image_index();
            if (i >= 0) attempt([&] { action(static_cast<size_t>(i), GfxImage(doc_.content().images[static_cast<size_t>(i)].value)); });
        });
        return b;
    };
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(button("Save picture…", "As PNG", [this](size_t, const GfxImage& i) {
        const QImage picture = doc_.image(i.file);
        const QString p = QFileDialog::getSaveFileName(this, "Save picture", QFileInfo(q(i.file)).completeBaseName() + ".png", "PNG (*.png)");
        if (!p.isEmpty() && !picture.save(p)) throw std::runtime_error("Could not write " + p.toStdString());
    }));
    buttons->addWidget(button("Replace picture…", "Writes the .dds file at once. The old one is kept as .before-edits.dds",
                              [this](size_t, const GfxImage& i) {
        const QString p = QFileDialog::getOpenFileName(this, "Replace with", {}, "Pictures (*.png *.jpg *.bmp)");
        if (p.isEmpty()) return;
        doc_.replace_image(i.file, QImage(p));
        statusBar()->showMessage("Written: " + doc_.image_path(i.file));
    }));
    buttons->addWidget(button("Use another file…", "Another .dds beside the movie", [this](size_t index, GfxImage i) {
        const QString folder = QFileInfo(doc_.path()).absolutePath();
        const QString p = QFileDialog::getOpenFileName(this, "Use another file", folder, "Pictures (*.dds)");
        if (p.isEmpty()) return;
        i.file = QDir(folder).relativeFilePath(p).toStdString();
        doc_.set_image(index, i);
    }));
    buttons->addStretch();
    auto* right = new QWidget;
    auto* layout = new QVBoxLayout(right);
    layout->addWidget(image_, 1);
    layout->addWidget(image_info_);
    layout->addLayout(buttons);
    auto* splitter = new QSplitter;
    splitter->addWidget(images_);
    splitter->addWidget(right);
    splitter->setSizes({640, 400});
    tabs_->addTab(splitter, "Pictures");
}

void MainWindow::build_scripts() {
    script_filter_ = new QLineEdit;
    script_filter_->setPlaceholderText("Find a string…");
    script_filter_->setClearButtonEnabled(true);
    connect(script_filter_, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int r = 0; r < scripts_->rowCount(); ++r) scripts_->setRowHidden(r, !scripts_->item(r, 1)->text().contains(text, Qt::CaseInsensitive));
    });
    scripts_ = table({"Script", "String"}, 1);
    scripts_->setColumnWidth(0, 330);
    connect(scripts_, &QTableWidget::cellChanged, this, [this](int row, int column) {
        if (filling_ || column != 1) return;
        const auto* where = scripts_->item(row, 0);
        const size_t script = where->data(Qt::UserRole).toULongLong(), string = where->data(Qt::UserRole + 1).toULongLong();
        attempt([&] { doc_.set_script_string(script, string, scripts_->item(row, 1)->text().toStdString()); });
    });
    auto* note = new QLabel("The strings of the movie's scripts: names of variables and functions as well as texts. "
                            "Change only texts, unless you know what uses the name.");
    note->setWordWrap(true);
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(note);
    layout->addWidget(script_filter_);
    layout->addWidget(scripts_);
    tabs_->addTab(page, "Script strings");
    code_ = new CodeView(doc_);
    tabs_->addTab(code_, "Code");
}

void MainWindow::build_names() {
    names_ = new QTreeWidget;
    names_->setHeaderLabels({"Name", "Character", "Where"});
    names_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    names_->setAlternatingRowColors(true);
    tabs_->addTab(names_, "Names");
}

// ---- files --------------------------------------------------------------------

bool MainWindow::attempt(const std::function<void()>& work) {
    try {
        work();
        return true;
    } catch (const std::exception& e) {
        QMessageBox::warning(this, "Not done", QString::fromUtf8(e.what()));
        return false;
    }
}

void MainWindow::open_path(const QString& path) {
    if (QFileInfo(path).isDir()) return list_folder(path);
    open_movie(path);
}

void MainWindow::reopen_folder() {
    const QString folder = QSettings().value("folder").toString();
    if (QFileInfo(folder).isDir()) list_folder(folder);
}

void MainWindow::list_folder(const QString& folder) {
    folder_ = folder;
    files_->clear();
    QStringList names;
    for (QDirIterator it(folder, {"*.gfx", "*.swf"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QString p = it.next();
        if (!p.contains(".before-edits.")) names << QDir(folder).relativeFilePath(p);
    }
    names.sort(Qt::CaseInsensitive);
    files_->addItems(names);
    QSettings().setValue("folder", folder);
    statusBar()->showMessage(QString("%1 movies in %2").arg(names.size()).arg(folder));
}

bool MainWindow::open_movie(const QString& path) {
    if (doc_.is_open() && QFileInfo(path) == QFileInfo(doc_.path())) return true;
    if (!may_close()) return false;
    return attempt([&] { doc_.open(path); });
}

bool MainWindow::save() {
    commit_text();
    if (!doc_.is_open()) return true;
    if (!attempt([&] { doc_.save(); })) return false;
    statusBar()->showMessage("Saved " + doc_.path());
    return true;
}

bool MainWindow::may_close() {
    commit_text();
    if (!doc_.is_modified()) return true;
    const auto answer = QMessageBox::question(this, "Unsaved changes", "Save the changes to " + QFileInfo(doc_.path()).fileName() + "?",
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save());
}

void MainWindow::closeEvent(QCloseEvent* event) { event->setAccepted(may_close()); }

// ---- showing ------------------------------------------------------------------

QString MainWindow::place_of(const GfxTagPath& path) const {
    if (path.size() < 2) return "Movie";
    const auto& tag = doc_.movie().tags.at(path.front());
    const int id = tag.data[0] | tag.data[1] << 8;
    const QString name = doc_.name_of(static_cast<uint32_t>(id));
    return QString("Sprite %1").arg(id) + (name.isEmpty() ? QString() : " (" + name + ")");
}

int MainWindow::text_index() const { return texts_->currentRow() < static_cast<int>(doc_.content().texts.size()) ? texts_->currentRow() : -1; }
int MainWindow::image_index() const { return images_->currentRow() < static_cast<int>(doc_.content().images.size()) ? images_->currentRow() : -1; }

void MainWindow::fill() {
    filling_ = true;
    const QString had = language_->currentText();
    language_->clear();
    for (const auto& l : doc_.languages()) language_->addItem(q(l));
    language_->setCurrentText(had);
    language_->setVisible(language_->count() > 0);
    texts_->setRowCount(0);
    images_->setRowCount(0);
    play_->setChecked(false);
    scripts_on_->setChecked(false);
    sprites_->clear();
    sprites_->addItem("The movie");
    for (const auto& e : doc_.content().exports)
        for (const auto& [id, name] : e.value.names)
            for (const auto& t : doc_.movie().tags)
                if (t.type == 39 && t.data.size() > 1 && (t.data[0] | t.data[1] << 8) == id) sprites_->addItem("Sprite " + q(name), id);
    view_->show_document(doc_, language_->currentText().toStdString(), false);
    layers_shown_.clear();

    names_->clear();
    auto section = [this](const QString& title) {
        auto* s = new QTreeWidgetItem(names_, {title});
        s->setExpanded(true);
        return s;
    };
    const GfxContent& c = doc_.content();
    if (!c.exports.empty()) {
        auto* s = section("Names in this movie");
        for (const auto& e : c.exports)
            for (const auto& [id, name] : e.value.names) new QTreeWidgetItem(s, {q(name), QString::number(id)});
    }
    for (const auto& i : c.imports) {
        auto* s = section("From " + q(i.value.url));
        for (const auto& [id, name] : i.value.names) new QTreeWidgetItem(s, {q(name), QString::number(id)});
    }
    if (!c.labels.empty()) {
        auto* s = section("Frame labels");
        for (const auto& l : c.labels) new QTreeWidgetItem(s, {q(l.value), "", place_of(l.path)});
    }
    fill_scripts();
    filling_ = false;
    refresh();
    if (texts_->rowCount()) texts_->selectRow(0);
    if (images_->rowCount()) images_->selectRow(0);
    tabs_->setTabText(1, QString("Texts (%1)").arg(c.texts.size()));
    tabs_->setTabText(2, QString("Pictures (%1)").arg(c.images.size()));
    if (doc_.is_open()) {
        setWindowTitle(QFileInfo(doc_.path()).fileName() + "[*] — GFX Editor");
        const auto& f = doc_.movie().frame_size;
        statusBar()->showMessage(QString("%1 — %2 × %3, %4 frames. %5").arg(doc_.path()).arg((f.x_max - f.x_min) / 20).arg((f.y_max - f.y_min) / 20)
                                     .arg(doc_.movie().frame_count).arg(doc_.languages().empty() ? "No locale.xml found; load one from the File menu." : ""));
    }
}

void MainWindow::fill_scripts() {
    const GfxContent& c = doc_.content();
    int rows = 0;
    for (const auto& s : c.scripts) rows += static_cast<int>(s.value.pool.size());
    scripts_->setRowCount(rows);
    int row = 0;
    for (size_t i = 0; i < c.scripts.size(); ++i) {
        const auto& s = c.scripts[i];
        QString where = place_of(s.path);
        if (s.value.sprite) {
            const QString name = doc_.name_of(*s.value.sprite);
            where = QString("Class of sprite %1").arg(*s.value.sprite) + (name.isEmpty() ? QString() : " (" + name + ")");
        }
        for (size_t k = 0; k < s.value.pool.size(); ++k, ++row) {
            set(scripts_, row, 0, where);
            scripts_->item(row, 0)->setData(Qt::UserRole, static_cast<qulonglong>(i));
            scripts_->item(row, 0)->setData(Qt::UserRole + 1, static_cast<qulonglong>(k));
            set(scripts_, row, 1, q(s.value.pool[k]), true);
            scripts_->setRowHidden(row, !scripts_->item(row, 1)->text().contains(script_filter_->text(), Qt::CaseInsensitive));
        }
    }
    tabs_->setTabText(3, QString("Script strings (%1)").arg(rows));
}

void MainWindow::refresh() {
    code_->changed();
    filling_ = true;
    const GfxContent& c = doc_.content();
    const std::string language = language_->currentText().toStdString();
    texts_->setRowCount(static_cast<int>(c.texts.size()));
    for (int r = 0; r < texts_->rowCount(); ++r) {
        const GfxEditText& t = c.texts[static_cast<size_t>(r)].value;
        set(texts_, r, 0, QString::number(t.id));
        set(texts_, r, 1, doc_.name_of(t.id));
        set(texts_, r, 2, plain(q(doc_.resolved(t.text.value_or(""), language)), t.flags & GfxEditText::Html));
        set(texts_, r, 3, q(t.variable));
    }
    images_->setRowCount(static_cast<int>(c.images.size()));
    for (int r = 0; r < images_->rowCount(); ++r) {
        const GfxImage& i = c.images[static_cast<size_t>(r)].value;
        set(images_, r, 0, QString::number(i.id));
        set(images_, r, 1, q(i.export_name));
        set(images_, r, 2, q(i.file));
        set(images_, r, 3, QString("%1 × %2").arg(i.width).arg(i.height));
        QString size = "not there";
        try {
            const QImage picture = doc_.image(i.file);
            size = QString("%1 × %2").arg(picture.width()).arg(picture.height());
        } catch (const std::exception&) {
            if (!doc_.image_path(i.file).isEmpty()) size = "cannot be read";
        }
        set(images_, r, 4, size);
    }
    // Script strings change one at a time here, or by an undo.
    int row = 0;
    for (const auto& s : c.scripts)
        for (const auto& text : s.value.pool) {
            if (auto* item = scripts_->item(row++, 1); item && item->text() != q(text)) item->setText(q(text));
        }
    view_->show_document(doc_, language, true);
    show_frames();
    show_note();
    filling_ = false;
    show_text();
    show_image();
}

void MainWindow::show_text() {
    if (filling_) return;
    filling_ = true;
    const int i = text_index();
    for (QWidget* w : std::initializer_list<QWidget*>{text_, preview_, phrases_, variable_, height_, color_, align_, multiline_, wrap_, html_})
        w->setEnabled(i >= 0);
    const GfxEditText t = i >= 0 ? doc_.content().texts[static_cast<size_t>(i)].value : GfxEditText{};
    const QString raw = q(t.text.value_or(""));
    text_->setProperty("row", i);  // whose text this is, when the selection moves on
    if (typed(text_, t.text.value_or("")) != t.text.value_or("")) text_->setPlainText(raw);
    text_->document()->setModified(false);
    text_->setPlaceholderText(t.text ? "" : "no text at the start; a script or variable gives it");
    const std::string language = language_->currentText().toStdString();
    const QString shown = q(doc_.resolved(t.text.value_or(""), language));
    if (t.flags & GfxEditText::Html) preview_->setHtml(shown);
    else preview_->setPlainText(shown);
    // White text is common; show it on gray.
    preview_->setStyleSheet("background: #808890;");

    const auto ids = Document::phrases_in(t.text.value_or(""));
    phrases_->setRowCount(static_cast<int>(ids.size()));
    for (int r = 0; r < phrases_->rowCount(); ++r) {
        const auto text = doc_.phrase(ids[static_cast<size_t>(r)], language);
        set(phrases_, r, 0, q(ids[static_cast<size_t>(r)]));
        set(phrases_, r, 1, text ? q(*text) : QString(), true);
        if (!text) phrases_->item(r, 1)->setToolTip("Not in locale.xml");
    }
    phrases_->setColumnWidth(0, 330);
    variable_->setText(q(t.variable));
    height_->setText(QString::number(t.height / 20.0));
    height_->setEnabled(i >= 0 && t.font);
    align_->setCurrentIndex(t.layout ? std::min<int>(t.layout->align, 3) : 0);
    align_->setEnabled(i >= 0 && t.layout);
    multiline_->setChecked(t.flags & GfxEditText::Multiline);
    wrap_->setChecked(t.flags & GfxEditText::WordWrap);
    html_->setChecked(t.flags & GfxEditText::Html);
    if (t.color) {
        const auto& k = *t.color;
        color_->setText(QString::asprintf("#%02X%02X%02X", k[0], k[1], k[2]));
        color_->setStyleSheet(QString("background: rgb(%1,%2,%3); color: %4;").arg(k[0]).arg(k[1]).arg(k[2]).arg(k[0] + k[1] + k[2] > 380 ? "black" : "white"));
    } else {
        color_->setText("not set");
        color_->setStyleSheet({});
    }
    filling_ = false;
}

void MainWindow::commit_text() {
    if (filling_) return;
    const int i = text_->property("row").toInt();
    if (i < 0 || i >= static_cast<int>(doc_.content().texts.size())) return;
    const GfxEditText was = doc_.content().texts[static_cast<size_t>(i)].value;
    GfxEditText t = was;
    if (text_->document()->isModified()) {
        const std::string text = typed(text_, t.text.value_or(""));
        if (text != t.text.value_or("")) t.text = text;
    }
    if (variable_->isModified()) t.variable = variable_->text().toStdString();
    bool ok = false;
    const double size = height_->text().toDouble(&ok);
    if (t.font && ok && size > 0 && size < 3276 && height_->text() != QString::number(t.height / 20.0)) t.height = static_cast<uint16_t>(size * 20 + 0.5);
    if (t.layout && align_->currentIndex() != std::min<int>(t.layout->align, 3)) t.layout->align = static_cast<uint8_t>(align_->currentIndex());
    auto flag = [&](uint16_t bit, bool on) { t.flags = static_cast<uint16_t>(on ? t.flags | bit : t.flags & ~bit); };
    flag(GfxEditText::Multiline, multiline_->isChecked());
    flag(GfxEditText::WordWrap, wrap_->isChecked());
    flag(GfxEditText::Html, html_->isChecked());
    attempt([&] { doc_.set_text(static_cast<size_t>(i), t); });
}

void MainWindow::show_image() {
    if (filling_) return;
    const int i = image_index();
    image_->clear();
    image_info_->clear();
    if (i < 0) return;
    const GfxImage& g = doc_.content().images[static_cast<size_t>(i)].value;
    try {
        const QImage picture = doc_.image(g.file);
        image_->setPixmap(on_squares(picture, image_->size().expandedTo({320, 320}) - QSize(8, 8)));
        QString info = doc_.image_path(g.file);
        if (picture.width() != g.width || picture.height() != g.height)
            info += QString("\nThe game stretches it to %1 × %2.").arg(g.width).arg(g.height);
        image_info_->setText(info);
    } catch (const std::exception& e) {
        image_info_->setText(QString::fromUtf8(e.what()));
    }
}

} // namespace gfx_editor
