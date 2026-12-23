#pragma once
// movie_view.h — draws a movie's frames.
//
// Timelines run as in the game, scripts do not: except that a frame whose only action is stop()
// stops there. So a screen that its script fills or arranges looks as it does before that.
// Shadows and glows are drawn; blurs of things themselves, which 1.10.64 does not have, are not.

#include "document.h"
#include "scaleform/gfx/gfx_scene.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QTimer>
#include <QWidget>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace gfx_editor {

class Library;

// One movie with its pictures.
class Movie {
public:
    Movie(Library& library, QString path, lu::assets::GfxScene scene);

    struct Found { Movie* movie = nullptr; const lu::assets::GfxCharacter* character = nullptr; uint16_t id = 0; };
    Found character(uint16_t id);                     // here, or in the movie it is imported from
    std::optional<QImage> picture(uint16_t id);       // of a bitmap character, in its size in the movie's units
    const std::vector<std::map<uint16_t, lu::assets::GfxPlacement>>& frames(const lu::assets::GfxTimeline& timeline);
    const QPainterPath& path(const lu::assets::GfxLayer& layer);

    Library& library;
    const QString path_;
    const lu::assets::GfxScene scene;

private:
    // What each frame shows, by depth; with the frame where each thing came
    std::map<const lu::assets::GfxTimeline*, std::vector<std::map<uint16_t, lu::assets::GfxPlacement>>> frames_;
    std::map<const lu::assets::GfxLayer*, QPainterPath> paths_;
    std::map<uint16_t, std::optional<QImage>> pictures_;
};

// The open movie and all it imports from.
class Library {
public:
    // The open one, from the document rather than from the disk.
    Movie* open(const Document& document);
    Movie* load(const QString& path);  // nullptr if it cannot be read
    // A font with outlines: the character's own, or by its name in any loaded movie.
    struct Font { const lu::assets::GfxFont* outlines = nullptr; const lu::assets::GfxFont* own = nullptr; };
    Font font(Movie& movie, uint16_t id);
    const lu::assets::GfxFont* font(const QString& name, bool bold);
    static int glyph(const lu::assets::GfxFont& font, char16_t code);  // -1: none
    const QPainterPath& glyph_path(const lu::assets::GfxFont& font, int index);

    QStringList missing;  // what could not be found or read
    const Document* document = nullptr;
    std::string language;

private:
    void find_fonts();
    std::map<QString, std::unique_ptr<Movie>> movies_;
    std::multimap<QString, const lu::assets::GfxFont*> fonts_;
    bool fonts_known_ = false;
    std::map<std::pair<const lu::assets::GfxFont*, int>, QPainterPath> glyphs_;
    std::map<const lu::assets::GfxFont*, std::map<char16_t, int>> codes_;
};

// Something placed in a movie, with the frame it is at.
struct Instance {
    Movie* movie = nullptr;
    const lu::assets::GfxCharacter* character = nullptr;
    const lu::assets::GfxTimeline* timeline = nullptr;  // sprites and the movie itself
    lu::assets::GfxPlacement placement;
    uint16_t id = 0;
    size_t frame = 0;
    bool stopped = false;
    std::map<int, Instance> children;  // by depth

    void go_to(size_t frame);
    void advance();
};

// A movie at its first frame, without its background: what the client paints onto a minifig.
// Its scripts do not run; the functions below do what they would. Things are named by their
// path, "TorsoBindPoint_Game/Torso/Base"; the functions return whether there is one.
class StillMovie {
public:
    explicit StillMovie(const QString& path);
    ~StillMovie();
    bool is_open() const { return root_.timeline; }
    // MovieClipLoader.loadClip: the first frame of another movie in place of what is in the thing
    bool load_into(const QString& name, const QString& path);
    bool set_color(const QString& name, const QColor& color);  // Color.setRGB: all of it in one color
    bool remove(const QString& name);
    QImage picture(QSize size) const;
    const QStringList& missing() const { return library_->missing; }

private:
    Instance* find(const QString& name);
    static Instance start(Movie& movie);
    std::unique_ptr<Library> library_;
    Movie* movie_ = nullptr;
    Instance root_;
};

// Where something is: its depth in the movie, then in the sprite it is in, and so on.
using LayerPath = std::vector<int>;

class MovieView : public QWidget {
    Q_OBJECT
public:
    explicit MovieView(QWidget* parent = nullptr);

    // Show the document's movie, or one sprite of it. keep_frame: after an edit.
    void show_document(const Document& document, const std::string& language, bool keep_frame);
    void show_sprite(std::optional<uint16_t> id);
    size_t frame_count() const;
    size_t frame() const { return frame_; }
    void set_frame(size_t frame);
    void set_playing(bool on);
    const QStringList& missing() const { return library_->missing; }
    QImage render(QSize size);  // what is shown now, on the movie's background

    // What is on the screen now, from the bottom up
    struct Layer {
        int depth = 0;
        QString name, what;
        bool mask = false;      // not seen itself: it cuts what is above it
        std::vector<Layer> inside;
    };
    std::vector<Layer> layers() const;
    const std::set<LayerPath>& hidden() const { return hidden_; }
    void set_hidden(std::set<LayerPath> hidden);  // kept over the frames, until another movie is shown
    void set_marked(std::optional<LayerPath> path);
    std::optional<LayerPath> layer_at(QPointF at, QSizeF room);

signals:
    void frame_changed(int frame);
    void layer_clicked(const std::vector<int>& path);  // empty: nothing there

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    void restart();
    void draw(QPainter& p, QSizeF room);
    QTransform stage_transform(QSizeF room) const;
    std::unique_ptr<Library> library_;
    Movie* movie_ = nullptr;
    std::optional<uint16_t> sprite_;
    Instance root_;
    size_t frame_ = 0;
    std::set<LayerPath> hidden_;
    std::optional<LayerPath> marked_;
    QTimer timer_;
};

} // namespace gfx_editor
