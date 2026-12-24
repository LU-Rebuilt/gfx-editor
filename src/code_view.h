#pragma once
// code_view.h — all scripts of a movie as ActionScript or as single actions, to read and to search.

#include "document.h"
#include "scaleform/gfx/gfx_scene.h"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QWidget>

namespace gfx_editor {

class CodeView : public QWidget {
    Q_OBJECT
public:
    explicit CodeView(Document& document, QWidget* parent = nullptr);

    void changed();             // the document's movie is another one or was edited
    void find(const QString& text);
    QStringList titles() const; // of the scripts that are listed
    QString shown() const { return text_->toPlainText(); }
    void show_script(int row) { list_->setCurrentRow(row); }

protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    struct Script { QString title, source, actions; };
    void load();                // when it is first needed: hundreds of scripts take a moment
    void filter();
    void show_current();
    void find_next();           // in this script, then in the next one that has it
    void save_all();
    const QString& text_of(const Script& s) const { return kind_->currentIndex() ? s.actions : s.source; }

    Document& document_;
    std::vector<Script> scripts_;
    bool stale_ = true;
    QLineEdit* find_;
    QComboBox* kind_;
    QListWidget* list_;
    QPlainTextEdit* text_ = nullptr;
    QLabel* note_;
};

} // namespace gfx_editor
