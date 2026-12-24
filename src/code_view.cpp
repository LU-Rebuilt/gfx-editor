#include "code_view.h"

#include "scaleform/gfx/gfx_actions.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QVBoxLayout>

namespace gfx_editor {

using namespace lu::assets;

namespace {

class Colors : public QSyntaxHighlighter {
public:
    explicit Colors(QTextDocument* d, bool dark) : QSyntaxHighlighter(d) { set(dark); }

    void set(bool dark) {
        rules_.clear();
        auto add = [this](const QString& pattern, const QColor& color, bool bold = false) {
            QTextCharFormat f;
            f.setForeground(color);
            if (bold) f.setFontWeight(QFont::Bold);
            rules_.emplace_back(QRegularExpression(pattern), f);
        };
        add("\\b(class|extends|implements|function|var|static|if|else|for|in|while|do|switch|case|default|break|continue|return|new|delete|typeof|"
            "instanceof|with|try|catch|finally|throw|get|set|tellTarget)\\b", dark ? QColor("#8ab4f8") : QColor("#1a4fa3"), true);
        add("\\b(true|false|null|undefined|this|super|arguments|_root|_parent|_global|NaN|Infinity)\\b", dark ? QColor("#c58af9") : QColor("#7b2fa3"));
        add("\\b-?\\d+(\\.\\d+)?(e[+-]?\\d+)?\\b", dark ? QColor("#f6b26b") : QColor("#9a4b00"));
        add("\"(\\\\.|[^\"\\\\])*\"", dark ? QColor("#a5d6a7") : QColor("#1c6b3c"));
        add("^\\s*//.*$", dark ? QColor("#9aa3ad") : QColor("#626a73"));
    }

protected:
    void highlightBlock(const QString& text) override {
        for (const auto& [pattern, format] : rules_)  // a later one goes over an earlier one
            for (auto m = pattern.globalMatch(text); m.hasNext();) {
                const auto found = m.next();
                setFormat(static_cast<int>(found.capturedStart()), static_cast<int>(found.capturedLength()), format);
            }
    }

private:
    std::vector<std::pair<QRegularExpression, QTextCharFormat>> rules_;
};

bool is_dark(const QWidget* w) { return w->palette().color(QPalette::Base).lightness() < 128; }

QString joined(const std::vector<std::string>& lines) {
    std::string all;
    for (const auto& l : lines) all += l + "\n";
    return QString::fromStdString(all);
}

} // namespace

void CodeView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() != QEvent::PaletteChange || !text_) return;
    for (auto* highlighter : text_->document()->findChildren<QSyntaxHighlighter*>()) {
        static_cast<Colors*>(highlighter)->set(is_dark(this));  // the only one there is
        highlighter->rehighlight();
    }
}

CodeView::CodeView(Document& document, QWidget* parent) : QWidget(parent), document_(document) {
    find_ = new QLineEdit;
    find_->setPlaceholderText("Find in all scripts… (Enter: next)");
    find_->setClearButtonEnabled(true);
    kind_ = new QComboBox;
    kind_->addItems({"ActionScript", "Single actions"});
    auto* save = new QPushButton("Save all as text…");
    auto* top = new QHBoxLayout;
    top->addWidget(find_, 1);
    top->addWidget(kind_);
    top->addWidget(save);

    list_ = new QListWidget;
    text_ = new QPlainTextEdit;
    text_->setReadOnly(true);
    text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    new Colors(text_->document(), is_dark(this));
    auto* split = new QSplitter;
    split->addWidget(list_);
    split->addWidget(text_);
    split->setStretchFactor(1, 1);
    split->setSizes({300, 700});

    note_ = new QLabel("Made from the compiled code, only to read. _loc2_ and the like are local variables whose names the code does not keep. "
                       "Texts can be changed under Script strings.");
    note_->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(split, 1);
    layout->addWidget(note_);

    connect(find_, &QLineEdit::textChanged, this, &CodeView::filter);
    connect(find_, &QLineEdit::returnPressed, this, &CodeView::find_next);
    connect(kind_, &QComboBox::currentIndexChanged, this, &CodeView::filter);
    connect(list_, &QListWidget::currentRowChanged, this, &CodeView::show_current);
    connect(save, &QPushButton::clicked, this, &CodeView::save_all);
}

void CodeView::changed() {
    stale_ = true;
    if (isVisible()) load();
}

void CodeView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (stale_) load();
}

void CodeView::load() {
    stale_ = false;
    scripts_.clear();
    if (document_.is_open()) {
        auto sprite = [this](int id) {
            const QString name = document_.name_of(static_cast<uint32_t>(id));
            return name.isEmpty() ? QString("Sprite %1").arg(id) : name;
        };
        std::vector<Script> classes, others;
        for (const GfxCode& c : gfx_code(document_.movie()).code) {
            Script s;
            s.source = joined(gfx_decompile(c.code).lines);
            try {
                s.actions = joined(gfx_disassemble(c.code));
            } catch (const std::exception& e) {
                s.actions = QString("; %1\n").arg(e.what());
            }
            const QString in = c.sprite ? sprite(*c.sprite) : "Movie";
            switch (c.where) {
                case GfxCode::Where::Frame: s.title = QString("%1, frame %2").arg(in).arg(c.frame + 1); break;
                case GfxCode::Where::Class: {
                    static const QRegularExpression name("^class ([\\w$.]+)", QRegularExpression::MultilineOption);
                    const auto m = name.match(s.source);
                    s.title = m.hasMatch() ? "class " + m.captured(1) : "Set-up of " + sprite(c.character);
                    break;
                }
                case GfxCode::Where::Clip:
                    s.title = QString("%1, %2: %3").arg(in, c.name.empty() ? sprite(c.character) : QString::fromStdString(c.name), QString::fromStdString(c.on));
                    break;
                case GfxCode::Where::Button: s.title = QString("Button %1: %2").arg(c.character).arg(QString::fromStdString(c.on)); break;
            }
            (c.where == GfxCode::Where::Class ? classes : others).push_back(std::move(s));
        }
        std::stable_sort(classes.begin(), classes.end(), [](const Script& a, const Script& b) { return a.title.compare(b.title, Qt::CaseInsensitive) < 0; });
        // What the movie itself does first, then its classes, then what is in its sprites
        const auto own = std::stable_partition(others.begin(), others.end(), [](const Script& s) { return s.title.startsWith("Movie, "); });
        scripts_.assign(std::make_move_iterator(others.begin()), std::make_move_iterator(own));
        scripts_.insert(scripts_.end(), std::make_move_iterator(classes.begin()), std::make_move_iterator(classes.end()));
        scripts_.insert(scripts_.end(), std::make_move_iterator(own), std::make_move_iterator(others.end()));
    }
    filter();
}

void CodeView::filter() {
    const auto* now = list_->currentItem();
    const int kept = now ? now->data(Qt::UserRole).toInt() : 0;
    const QString wanted = find_->text();
    list_->blockSignals(true);
    list_->clear();
    int row = 0;
    for (size_t i = 0; i < scripts_.size(); ++i) {
        const Script& s = scripts_[i];
        if (!wanted.isEmpty() && !s.title.contains(wanted, Qt::CaseInsensitive) && !text_of(s).contains(wanted, Qt::CaseInsensitive)) continue;
        auto* item = new QListWidgetItem(s.title, list_);
        item->setToolTip(s.title);
        item->setData(Qt::UserRole, static_cast<int>(i));
        if (static_cast<int>(i) == kept) row = list_->count() - 1;
    }
    list_->setCurrentRow(list_->count() ? row : -1);
    list_->blockSignals(false);
    show_current();
}

void CodeView::show_current() {
    const auto* item = list_->currentItem();
    if (!item) return text_->setPlainText({});
    text_->setPlainText(text_of(scripts_[static_cast<size_t>(item->data(Qt::UserRole).toInt())]));
    if (!find_->text().isEmpty()) text_->find(find_->text());
}

void CodeView::find_next() {
    if (find_->text().isEmpty() || text_->find(find_->text()) || !list_->count()) return;
    const int next = (list_->currentRow() + 1) % list_->count();
    if (next == list_->currentRow()) show_current();  // from its beginning
    else list_->setCurrentRow(next);
}

void CodeView::find(const QString& text) { find_->setText(text); }

QStringList CodeView::titles() const {
    QStringList out;
    for (int i = 0; i < list_->count(); ++i) out << list_->item(i)->text();
    return out;
}

void CodeView::save_all() {
    if (scripts_.empty()) return;
    const QFileInfo movie(document_.path());
    const QString path = QFileDialog::getSaveFileName(this, "Save all scripts", QDir::home().filePath(movie.completeBaseName() + ".as.txt"), "Text (*.txt *.as)");
    if (path.isEmpty()) return;
    QSaveFile file(path);
    bool ok = file.open(QIODevice::WriteOnly);
    for (const Script& s : scripts_) ok = ok && file.write(("// ==== " + s.title + " ====\n" + text_of(s) + "\n").toUtf8()) >= 0;
    if (!ok || !file.commit()) QMessageBox::warning(this, "Not saved", "Could not write:\n" + path);
}

} // namespace gfx_editor
