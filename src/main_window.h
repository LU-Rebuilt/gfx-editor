#pragma once

#include "code_view.h"
#include "document.h"
#include "movie_view.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QSlider>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTreeWidget>
#include <functional>

namespace gfx_editor {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);

    void open_path(const QString& path);  // a movie, or a folder whose movies are listed
    void reopen_folder();                 // the last one
    Document& document() { return doc_; }
    MovieView* view() { return view_; }

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void build_view();
    void build_texts();
    void build_images();
    void build_scripts();
    void build_names();
    void list_folder(const QString& folder);
    bool open_movie(const QString& path);
    bool may_close();  // asks about unsaved changes
    bool save();
    // Runs something that may throw; shows the message and returns false if it does.
    bool attempt(const std::function<void()>& work);

    void fill();              // everything, after a movie was opened
    void refresh();           // after a change
    void fill_scripts();
    void show_frames();
    void tell_movie();        // the line below the movie
    void show_note();
    void list_functions();
    void fill_layers();        // what is on the screen, if that changed
    void hide_layers(const std::function<bool(const LayerPath&)>& hide);
    void show_text();
    void show_image();
    void commit_text();
    int text_index() const;
    int image_index() const;
    QString place_of(const lu::assets::GfxTagPath& path) const;  // "Sprite 12 (button)"

    Document doc_;
    bool filling_ = false;

    QLineEdit* file_filter_;
    QListWidget* files_;
    QString folder_;
    QTabWidget* tabs_;
    QComboBox* language_;

    MovieView* view_;
    QComboBox* sprites_;
    QSlider* frames_;
    QPushButton* play_;
    QCheckBox* scripts_on_;
    QPlainTextEdit* log_;
    QLineEdit* tell_;
    QWidget* console_;
    QComboBox *can_call_, *state_;
    QLabel *frame_, *view_note_;
    QTreeWidget* layers_;
    QString layers_shown_;  // the list as text, to see whether it changed

    QTableWidget* texts_;
    QPlainTextEdit* text_;
    QTextBrowser* preview_;
    QTableWidget* phrases_;
    QLineEdit *variable_, *height_;
    QPushButton* color_;
    QComboBox* align_;
    QCheckBox *multiline_, *wrap_, *html_;

    QTableWidget* images_;
    QLabel *image_, *image_info_;

    QLineEdit* script_filter_;
    QTableWidget* scripts_;
    CodeView* code_;

    QTreeWidget* names_;
};

} // namespace gfx_editor
