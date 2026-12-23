#include "document.h"

#include "microsoft/dds/dds_pixels.h"
#include "scaleform/gfx/gfx_reader.h"
#include "scaleform/gfx/gfx_writer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QUndoCommand>

namespace gfx_editor {

using namespace lu::assets;

namespace {

[[noreturn]] void fail(const QString& message) { throw std::runtime_error(message.toStdString()); }

QByteArray read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) fail("Could not open " + path + ": " + file.errorString());
    return file.readAll();
}

std::span<const uint8_t> bytes_of(const QByteArray& b) {
    return {reinterpret_cast<const uint8_t*>(b.constData()), static_cast<size_t>(b.size())};
}

void write(const QString& path, const char* data, size_t size) {
    QSaveFile file(path);
    const auto n = static_cast<qint64>(size);
    if (!file.open(QIODevice::WriteOnly) || file.write(data, n) != n || !file.commit())
        fail("Could not write " + path + ": " + file.errorString());
}

void write(const QString& path, const std::vector<uint8_t>& data) {
    write(path, reinterpret_cast<const char*>(data.data()), data.size());
}

// Keep the original of a file that is about to be written over.
void keep_original(const QString& path) {
    const QFileInfo info(path);
    const QString backup = info.path() + "/" + info.completeBaseName() + ".before-edits." + info.suffix();
    if (!info.exists() || QFileInfo::exists(backup)) return;
    if (!QFile::copy(path, backup)) fail("Could not write the backup " + backup + ". Nothing was saved.");
}

} // namespace

class TagCommand : public QUndoCommand {
public:
    TagCommand(Document& d, const QString& text, GfxTagPath path, std::vector<uint8_t> before, std::vector<uint8_t> after)
        : QUndoCommand(text), d_(d), path_(std::move(path)), before_(std::move(before)), after_(std::move(after)) {}
    void undo() override { d_.put_tag(path_, before_); }
    void redo() override { d_.put_tag(path_, after_); }

private:
    Document& d_;
    GfxTagPath path_;
    std::vector<uint8_t> before_, after_;
};

class PhraseCommand : public QUndoCommand {
public:
    PhraseCommand(Document& d, std::string id, std::string language, std::optional<std::string> after)
        : QUndoCommand("Text " + QString::fromStdString(id)), d_(d), id_(std::move(id)), language_(std::move(language)),
          before_(d.phrase(id_, language_)), after_(std::move(after)) {}
    void undo() override { put(before_); }
    void redo() override { put(after_); }

private:
    void put(const std::optional<std::string>& text) {
        d_.locale_.set(id_, language_, text);
        d_.locale_changed_ = true;
        emit d_.changed();
    }
    Document& d_;
    std::string id_, language_;
    std::optional<std::string> before_, after_;
};

Document::Document(QObject* parent) : QObject(parent) {}

void Document::open(const QString& path) {
    const QByteArray data = read(path);
    GfxFile movie = gfx_parse(bytes_of(data));
    GfxContent content = gfx_content(movie);

    // The client folder has res/ with the movies and locale/ beside it.
    QString locale = locale_path_;
    LocaleFile texts = locale_;
    for (QDir dir = QFileInfo(path).absoluteDir(); locale.isEmpty();) {
        const QString there = dir.filePath("locale/locale.xml");
        if (QFileInfo::exists(there)) {
            try {
                texts = LocaleFile(read(there).toStdString());
                locale = there;
            } catch (const std::exception&) {}  // the movie can be opened without it
            break;
        }
        if (!dir.cdUp()) break;
    }

    movie_ = std::move(movie);
    content_ = std::move(content);
    path_ = path;
    if (locale_path_.isEmpty()) {
        locale_ = std::move(texts);
        locale_path_ = locale;
    }
    undo_.clear();
    undo_.setClean();
    movie_changed_ = locale_changed_ = false;
    emit opened();
}

void Document::load_locale(const QString& path) {
    LocaleFile texts(read(path).toStdString());
    if (locale_changed_) undo_.clear();  // its text edits were in the other file
    locale_ = std::move(texts);
    locale_path_ = path;
    locale_changed_ = false;
    emit changed();
}

void Document::save() { save_as(path_); }

void Document::save_as(const QString& path) {
    if (!is_open()) return;
    const auto data = gfx_write(movie_);
    if (gfx_write(gfx_parse(data)) != data) fail("The movie would not be read back the same. Nothing was saved.");
    if (movie_changed_ || path != path_) {
        keep_original(path);
        write(path, data);
        movie_changed_ = false;
    }
    if (locale_changed_) {
        keep_original(locale_path_);
        write(locale_path_, locale_.xml().data(), locale_.xml().size());
        locale_changed_ = false;
    }
    const bool other = path != path_;
    path_ = path;
    undo_.setClean();
    if (other) emit opened();  // its pictures are elsewhere now
}

QString Document::name_of(uint32_t character) const {
    for (const auto& e : content_.exports)
        for (const auto& [id, name] : e.value.names)
            if (id == character) return QString::fromStdString(name);
    return {};
}

void Document::put_tag(const GfxTagPath& path, const std::vector<uint8_t>& data) {
    gfx_replace_tag(movie_, path, data);
    content_ = gfx_content(movie_);
    movie_changed_ = true;
    emit changed();
}

void Document::push_tag(const QString& what, const GfxTagPath& path, std::vector<uint8_t> data) {
    auto before = gfx_tag_at(movie_, path).data;
    if (before != data) undo_.push(new TagCommand(*this, what, path, std::move(before), std::move(data)));
}

void Document::set_text(size_t index, const GfxEditText& text) {
    push_tag(QString("Text field %1").arg(text.id), content_.texts.at(index).path, gfx_encode(text));
}

void Document::set_image(size_t index, const GfxImage& image) {
    push_tag(QString("Picture %1").arg(image.id), content_.images.at(index).path, gfx_encode(image));
}

void Document::set_script_string(size_t script, size_t string, const std::string& text) {
    const auto& s = content_.scripts.at(script);
    auto pool = s.value.pool;
    pool.at(string) = text;
    const GfxTag tag = gfx_tag_at(movie_, s.path);
    push_tag("Script string", s.path, gfx_with_pool(tag.type, tag.data, pool));
}

std::optional<std::string> Document::phrase(const std::string& id, const std::string& language) const {
    return locale_.text(id, language);
}

void Document::set_phrase(const std::string& id, const std::string& language, const std::optional<std::string>& text) {
    if (locale_path_.isEmpty()) fail("No locale.xml is loaded.");
    if (text != phrase(id, language)) undo_.push(new PhraseCommand(*this, id, language, text));
}

std::vector<std::string> Document::phrases_in(const std::string& text) {
    std::vector<std::string> out;
    for (size_t at = 0; (at = text.find("%[", at)) != std::string::npos;) {
        const size_t end = text.find(']', at);
        if (end == std::string::npos) break;
        out.push_back(text.substr(at + 2, end - at - 2));
        at = end + 1;
    }
    return out;
}

std::string Document::resolved(const std::string& text, const std::string& language) const {
    std::string out;
    size_t from = 0;
    for (size_t at = 0; (at = text.find("%[", at)) != std::string::npos;) {
        const size_t end = text.find(']', at);
        if (end == std::string::npos) break;
        if (const auto t = phrase(text.substr(at + 2, end - at - 2), language)) {
            out += text.substr(from, at - from) + *t;
            from = end + 1;
        }
        at = end + 1;
    }
    return out + text.substr(from);
}

QString Document::find_beside(const QString& movie, const std::string& file) {
    // Names in the movies often differ from the files in case.
    QDir dir = QFileInfo(movie).absoluteDir();
    QString name = QString::fromStdString(file);
    name.replace('\\', '/');
    const QStringList parts = name.split('/', Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (parts[i] == "..") {
            if (!dir.cdUp()) return {};
            continue;
        }
        const bool last = i + 1 == parts.size();
        QString found;
        for (const QString& e : dir.entryList((last ? QDir::Files : QDir::Dirs) | QDir::NoDotAndDotDot | QDir::Hidden))
            if (e == parts[i] || (found.isEmpty() && e.compare(parts[i], Qt::CaseInsensitive) == 0)) found = e;
        if (found.isEmpty()) return {};
        if (last) return dir.filePath(found);
        dir.cd(found);
    }
    return {};
}

QImage Document::image_beside(const QString& movie, const std::string& file) {
    const QString path = find_beside(movie, file);
    if (path.isEmpty()) fail(QString::fromStdString(file) + " is not beside the movie.");
    const QByteArray data = read(path);
    const DdsImage d = dds_decode(bytes_of(data));
    return QImage(d.rgba.data(), static_cast<int>(d.width), static_cast<int>(d.height), static_cast<qsizetype>(d.width) * 4,
                  QImage::Format_RGBA8888).copy();
}

void Document::replace_image(const std::string& file, const QImage& picture) {
    if (picture.isNull()) fail("That is not a picture.");
    const QImage rgba = picture.convertToFormat(QImage::Format_RGBA8888);
    std::vector<uint8_t> pixels;
    pixels.reserve(static_cast<size_t>(rgba.width()) * rgba.height() * 4);
    for (int y = 0; y < rgba.height(); ++y) pixels.insert(pixels.end(), rgba.constScanLine(y), rgba.constScanLine(y) + rgba.width() * 4);
    QString path = image_path(file);
    if (path.isEmpty()) path = QFileInfo(path_).absoluteDir().filePath(QString::fromStdString(file).replace('\\', '/'));
    keep_original(path);
    write(path, dds_encode_rgba(static_cast<uint32_t>(rgba.width()), static_cast<uint32_t>(rgba.height()), pixels));
    emit changed();
}

} // namespace gfx_editor
