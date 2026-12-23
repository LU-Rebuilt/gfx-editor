#pragma once
// document.h — one open movie (.gfx or .swf), the pictures beside it, and the locale.xml its
// texts refer to. Every change can be undone.

#include "netdevil/common/locale/locale_file.h"
#include "scaleform/gfx/gfx_content.h"

#include <QImage>
#include <QObject>
#include <QString>
#include <QUndoStack>
#include <optional>

namespace gfx_editor {

class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(QObject* parent = nullptr);

    // These throw std::runtime_error. Opening looks for ../locale/locale.xml above the movie.
    void open(const QString& path);
    // The first time a file is written over, the old one is kept beside it as
    // "<name>.before-edits.<type>".
    void save();
    void save_as(const QString& path);
    void load_locale(const QString& path);

    bool is_open() const { return !path_.isEmpty(); }
    bool is_modified() const { return !undo_.isClean(); }
    const QString& path() const { return path_; }
    const QString& locale_path() const { return locale_path_; }
    QUndoStack& undo() { return undo_; }

    const lu::assets::GfxFile& movie() const { return movie_; }
    const lu::assets::GfxContent& content() const { return content_; }
    // The name a character has for other movies and scripts, or empty.
    QString name_of(uint32_t character) const;

    // index: in the lists of content().
    void set_text(size_t index, const lu::assets::GfxEditText& text);
    void set_image(size_t index, const lu::assets::GfxImage& image);
    void set_script_string(size_t script, size_t string, const std::string& text);

    // Texts of locale.xml: "%[UI_HELLO]" in a movie's text stands for one.
    const std::vector<std::string>& languages() const { return locale_.languages(); }
    std::optional<std::string> phrase(const std::string& id, const std::string& language = {}) const;
    void set_phrase(const std::string& id, const std::string& language, const std::optional<std::string>& text);
    static std::vector<std::string> phrases_in(const std::string& text);
    // The text as the game shows it, for a language: phrases filled in.
    std::string resolved(const std::string& text, const std::string& language = {}) const;

    // The file of a picture: found beside the movie whatever its case; empty if it is not there.
    QString image_path(const std::string& file) const { return find_beside(path_, file); }
    QImage image(const std::string& file) const { return image_beside(path_, file); }  // throws
    static QString find_beside(const QString& movie, const std::string& file);
    static QImage image_beside(const QString& movie, const std::string& file);
    // Put another picture in place of the .dds; written at once, with a backup like save()'s.
    void replace_image(const std::string& file, const QImage& picture);

signals:
    void opened();
    void changed();  // the content, by an edit, an undo or a redo

private:
    friend class TagCommand;
    friend class PhraseCommand;
    void put_tag(const lu::assets::GfxTagPath& path, const std::vector<uint8_t>& data);
    void push_tag(const QString& what, const lu::assets::GfxTagPath& path, std::vector<uint8_t> data);

    QString path_, locale_path_;
    lu::assets::GfxFile movie_;
    lu::assets::GfxContent content_;
    lu::assets::LocaleFile locale_;
    bool movie_changed_ = false, locale_changed_ = false;  // since they were written
    QUndoStack undo_;
};

} // namespace gfx_editor
