#include "movie_view.h"

#include "scaleform/gfx/gfx_reader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace gfx_editor {

using namespace lu::assets;

namespace {

constexpr double kGradient = 819.2;  // half of a gradient's own square

QTransform transform(const GfxMatrix& m) { return {m.a, m.b, m.c, m.d, m.tx, m.ty}; }
QRectF rect_of(const GfxBox& b) { return QRectF(QPointF(b.x0, b.y0), QPointF(b.x1, b.y1)); }

// The one inside is applied first.
GfxColorTransform combined(const std::optional<GfxColorTransform>& inner, const GfxColorTransform& outer) {
    if (!inner) return outer;
    GfxColorTransform c;
    for (size_t i = 0; i < 4; ++i) {
        c.multiply[i] = inner->multiply[i] * outer.multiply[i];
        c.add[i] = inner->add[i] * outer.multiply[i] + outer.add[i];
    }
    return c;
}

QColor color(const GfxColor& c, const GfxColorTransform& t) {
    auto channel = [&](size_t i) { return static_cast<int>(std::clamp(c[i] * t.multiply[i] + t.add[i], 0.0, 255.0)); };
    return {channel(0), channel(1), channel(2), channel(3)};
}

bool changes_nothing(const GfxColorTransform& t) {
    return std::all_of(t.multiply.begin(), t.multiply.end(), [](double v) { return v == 1; }) &&
           std::all_of(t.add.begin(), t.add.end(), [](double v) { return v == 0; });
}

QImage tinted(QImage image, const GfxColorTransform& t) {
    if (changes_nothing(t)) return image;
    image = image.convertToFormat(QImage::Format_RGBA8888);
    std::array<std::array<uchar, 256>, 4> map;
    for (size_t c = 0; c < 4; ++c)
        for (int v = 0; v < 256; ++v) map[c][static_cast<size_t>(v)] = static_cast<uchar>(std::clamp(v * t.multiply[c] + t.add[c], 0.0, 255.0));
    for (int y = 0; y < image.height(); ++y) {
        uchar* p = image.scanLine(y);
        for (int x = 0; x < image.width() * 4; ++x) p[x] = map[static_cast<size_t>(x % 4)][p[x]];
    }
    return image;
}

double mix(double a, double b, double t) { return a + (b - a) * t; }
GfxColor mix(const GfxColor& a, const GfxColor& b, double t) {
    GfxColor c;
    for (size_t i = 0; i < 4; ++i) c[i] = static_cast<uint8_t>(std::lround(mix(a[i], b[i], t)));
    return c;
}
GfxMatrix mix(const GfxMatrix& a, const GfxMatrix& b, double t) {
    return {mix(a.a, b.a, t), mix(a.b, b.b, t), mix(a.c, b.c, t), mix(a.d, b.d, t), mix(a.tx, b.tx, t), mix(a.ty, b.ty, t)};
}
GfxFill mix(GfxFill a, const GfxFill& b, double t) {
    a.color = mix(a.color, b.color, t);
    a.matrix = mix(a.matrix, b.matrix, t);
    a.focal = mix(a.focal, b.focal, t);
    for (size_t i = 0; i < std::min(a.stops.size(), b.stops.size()); ++i)
        a.stops[i] = {mix(a.stops[i].at, b.stops[i].at, t), mix(a.stops[i].color, b.stops[i].color, t)};
    return a;
}

QPainterPath outline_path(const std::vector<GfxOutline>& outlines, const std::vector<GfxOutline>* end = nullptr, double t = 0) {
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    for (size_t o = 0; o < outlines.size(); ++o)
        for (size_t i = 0; i < outlines[o].size(); ++i) {
            GfxEdge e = outlines[o][i];
            if (end && t != 0) {
                const GfxEdge& b = (*end)[o][i];
                e = {mix(e.x0, b.x0, t), mix(e.y0, b.y0, t), mix(e.cx, b.cx, t), mix(e.cy, b.cy, t), mix(e.x1, b.x1, t), mix(e.y1, b.y1, t), e.curve};
            }
            if (i == 0) path.moveTo(e.x0, e.y0);
            if (e.curve) path.quadTo(e.cx, e.cy, e.x1, e.y1);
            else path.lineTo(e.x1, e.y1);
        }
    return path;
}

QPainter::CompositionMode blend_mode(uint8_t blend) {
    switch (blend) {
        case 3: return QPainter::CompositionMode_Multiply;
        case 4: return QPainter::CompositionMode_Screen;
        case 5: return QPainter::CompositionMode_Lighten;
        case 6: return QPainter::CompositionMode_Darken;
        case 7: return QPainter::CompositionMode_Difference;
        case 8: return QPainter::CompositionMode_Plus;
        case 13: return QPainter::CompositionMode_Overlay;
        case 14: return QPainter::CompositionMode_HardLight;
        default: return QPainter::CompositionMode_SourceOver;
    }
}

// The alpha of a picture blurred by a box, `passes` times; a box can end within a pixel.
void blur(std::vector<float>& a, int w, int h, double width, double height, int passes) {
    auto run = [&](int n, int count, int step, int line, double box) {
        const double reach = (std::max(1.0, box) - 1) / 2;
        if (reach <= 0) return;
        const int whole = static_cast<int>(reach);
        const float part = static_cast<float>(reach - whole), size = static_cast<float>(2 * reach + 1);
        std::vector<float> from(static_cast<size_t>(n));
        for (int l = 0; l < count; ++l) {
            float* at = a.data() + static_cast<ptrdiff_t>(l) * line;
            for (int i = 0; i < n; ++i) from[static_cast<size_t>(i)] = at[static_cast<ptrdiff_t>(i) * step];
            auto get = [&](int i) { return i < 0 || i >= n ? 0.0f : from[static_cast<size_t>(i)]; };
            double sum = 0;
            for (int i = -whole; i <= whole; ++i) sum += get(i);
            for (int i = 0; i < n; ++i) {
                at[static_cast<ptrdiff_t>(i) * step] = (static_cast<float>(sum) + part * (get(i - whole - 1) + get(i + whole + 1))) / size;
                sum += get(i + whole + 1) - get(i - whole);
            }
        }
    };
    for (int i = 0; i < std::max(1, passes); ++i) {
        run(w, h, 1, w, width);
        run(h, w, w, 1, height);
    }
}

// A picture with its shadows and glows, all of one size. `scale`: pixels per unit of the stage.
QImage filtered(const QImage& image, const std::vector<GfxFilter>& filters, double scale) {
    const int w = image.width(), h = image.height();
    QImage out = image;
    for (const GfxFilter& f : filters) {
        if (f.kind != GfxFilter::Kind::Shadow && f.kind != GfxFilter::Kind::Glow) continue;
        if (f.inner || f.knockout) continue;  // none in 1.10.64
        std::vector<float> alpha(static_cast<size_t>(w) * static_cast<size_t>(h));
        for (int y = 0; y < h; ++y) {
            const auto* p = reinterpret_cast<const QRgb*>(out.constScanLine(y));
            for (int x = 0; x < w; ++x) alpha[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = static_cast<float>(qAlpha(p[x]));
        }
        blur(alpha, w, h, f.blur_x * scale, f.blur_y * scale, f.passes);
        QImage under(image.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < h; ++y) {
            auto* p = reinterpret_cast<QRgb*>(under.scanLine(y));
            for (int x = 0; x < w; ++x) {
                const double a = std::clamp(alpha[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] * f.strength * f.color[3] / 255.0, 0.0, 255.0);
                p[x] = qPremultiply(qRgba(f.color[0], f.color[1], f.color[2], static_cast<int>(std::lround(a))));
            }
        }
        QImage both(image.size(), QImage::Format_ARGB32_Premultiplied);
        both.fill(Qt::transparent);
        QPainter p(&both);
        p.drawImage(QPointF(std::cos(f.angle), std::sin(f.angle)) * (f.kind == GfxFilter::Kind::Shadow ? f.distance * scale : 0), under);
        if (f.with_object) p.drawImage(0, 0, out);
        p.end();
        out = both;
    }
    return out;
}

} // namespace

// ---- movies -------------------------------------------------------------------

Movie::Movie(Library& l, QString path, GfxScene s) : library(l), path_(std::move(path)), scene(std::move(s)) {}

Movie::Found Movie::character(uint16_t id) {
    if (const auto c = scene.characters.find(id); c != scene.characters.end()) return {this, &c->second, id};
    const auto import = scene.imports.find(id);
    if (import == scene.imports.end()) return {};
    const QString url = QString::fromStdString(import->second.first).replace('\\', '/');
    Movie* other = nullptr;
    for (const QString& path : Library::named(path_, url)) if (!other) other = library.load(path);
    if (!other) {
        if (!library.missing.contains(url)) library.missing << url;
        return {};
    }
    const auto name = other->scene.exports.find(import->second.second);
    return name == other->scene.exports.end() || other == this ? Found{} : other->character(name->second);
}

std::optional<QImage> Movie::picture(uint16_t id) {
    if (const auto known = pictures_.find(id); known != pictures_.end()) return known->second;
    std::optional<QImage> out;
    if (const Found f = character(id); f.movie && f.movie != this) {
        out = f.movie->picture(f.id);
    } else if (const auto* b = f.character ? std::get_if<GfxBitmap>(&f.character->what) : nullptr) {
        if (b->part_of) {
            if (const auto whole = picture(*b->part_of)) {
                const Found base = character(*b->part_of);
                const auto* w = base.character ? std::get_if<GfxBitmap>(&base.character->what) : nullptr;
                const double kx = w && w->width > 0 ? whole->width() / w->width : 1, ky = w && w->height > 0 ? whole->height() / w->height : 1;
                out = whole->copy(QRectF(b->part.x0 * kx, b->part.y0 * ky, b->width * kx, b->height * ky).toRect());
            }
        } else {
            try {
                out = Document::image_beside(path_, b->file);
            } catch (const std::exception&) {
                library.missing << QString::fromStdString(b->file);
            }
        }
    }
    return pictures_[id] = out;
}

std::optional<QImage> Movie::file_picture(const std::string& file) {
    if (const auto known = file_pictures_.find(file); known != file_pictures_.end()) return known->second;
    std::string name = file;
    for (const char* scheme : {"img://", "file://"}) if (name.starts_with(scheme)) name = name.substr(std::strlen(scheme));
    while (name.starts_with("../")) name = name.substr(3);
    std::optional<QImage> out;
    // From the movie's folder or one above it, up to res
    for (QDir dir = QFileInfo(path_).absoluteDir(); !out && !name.empty();) {
        for (const std::string& n : {name, "textures/" + name})
            if (!out)
                try { out = Document::image_beside(dir.filePath("x"), n); } catch (const std::exception&) {}
        if (dir.dirName().compare("res", Qt::CaseInsensitive) == 0 || !dir.cdUp()) break;
    }
    if (!out) out = library.exported_picture(name);
    if (!out && !name.empty() && !library.missing.contains(QString::fromStdString(name))) library.missing << QString::fromStdString(name);
    return file_pictures_[file] = out;
}

const std::vector<std::map<uint16_t, GfxPlacement>>& Movie::frames(const GfxTimeline& timeline) {
    auto [at, added] = frames_.try_emplace(&timeline);
    auto& out = at->second;
    if (!added) return out;
    std::map<uint16_t, GfxPlacement> now;
    for (const auto& frame : timeline.frames) {
        for (const GfxPlacement& p : frame) {
            const auto old = now.find(p.depth);
            if (p.remove) {
                now.erase(p.depth);
            } else if (old == now.end() || !p.move) {
                if (p.character) now[p.depth] = p;
            } else {  // a change: what is not given stays
                GfxPlacement& o = old->second;
                if (p.character) o.character = p.character;
                if (p.matrix) o.matrix = p.matrix;
                if (p.color) o.color = p.color;
                if (p.ratio) o.ratio = p.ratio;
                if (p.clip) o.clip = p.clip;
                if (p.blend) o.blend = p.blend;
                if (p.filters) o.filters = p.filters;
                if (!p.name.empty()) o.name = p.name;
            }
        }
        out.push_back(now);
    }
    if (out.empty()) out.emplace_back();
    return out;
}

const QPainterPath& Movie::path(const GfxLayer& layer) {
    auto [at, added] = paths_.try_emplace(&layer);
    if (added) at->second = outline_path(layer.outlines);
    return at->second;
}

// ---- the library --------------------------------------------------------------

Movie* Library::open(const Document& d) {
    document = &d;
    movies_.clear();
    missing.clear();
    auto& m = movies_[QFileInfo(d.path()).absoluteFilePath().toLower()];
    m = std::make_unique<Movie>(*this, d.path(), gfx_scene(d.movie()));
    return m.get();
}

QStringList Library::named(const QString& from, const QString& url) {
    const QFileInfo file(QFileInfo(from).absoluteDir().filePath(QString(url).replace('\\', '/')));
    return {file.path() + "/" + file.completeBaseName() + ".gfx", file.filePath()};
}

QString Library::find_movie(const QString& path) {
    const QFileInfo wanted(path);
    // Any case, and for the shared movies any folder above
    for (QDir dir = wanted.absoluteDir();;) {
        for (const QString& name : dir.entryList({"*.gfx", "*.swf"}, QDir::Files))
            if (name.compare(wanted.fileName(), Qt::CaseInsensitive) == 0) return dir.filePath(name);
        // Not above the folder of the open movie's client part
        if (dir.dirName().compare("res", Qt::CaseInsensitive) == 0 || !dir.cdUp()) return {};
    }
}

static QByteArray bytes_in(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

std::optional<QImage> Library::exported_picture(const std::string& name) {
    for (const auto& [path, movie] : movies_) {
        if (!movie) continue;
        const auto id = movie->scene.exports.find(name);
        if (id == movie->scene.exports.end()) continue;
        const auto found = movie->character(id->second);
        const auto* b = found.character ? std::get_if<GfxBitmap>(&found.character->what) : nullptr;
        const auto image = b ? movie->picture(id->second) : std::nullopt;
        if (!image) continue;
        const QSize size(static_cast<int>(b->width), static_cast<int>(b->height));
        return size.isEmpty() || size == image->size() ? *image : image->scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return std::nullopt;
}

Movie* Library::load(const QString& path) {
    const QFileInfo wanted(path);
    const auto known = movies_.find(wanted.absoluteFilePath().toLower());
    if (known != movies_.end()) return known->second.get();
    auto& m = movies_[wanted.absoluteFilePath().toLower()];
    const QString found = find_movie(path);
    if (found.isEmpty()) return nullptr;
    const QByteArray data = bytes_in(found);
    try {
        m = std::make_unique<Movie>(*this, found, gfx_scene(gfx_parse({reinterpret_cast<const uint8_t*>(data.constData()), static_cast<size_t>(data.size())})));
    } catch (const std::exception&) {}
    return m.get();
}

void Library::find_fonts() {
    if (fonts_known_) return;
    fonts_known_ = true;
    // The game's own fonts are in a movie that many others import from.
    if (document) {
        const QDir dir = QFileInfo(document->path()).absoluteDir();
        load(dir.filePath("gfxfontlib.gfx"));
        for (QDir up = dir; up.dirName().compare("res", Qt::CaseInsensitive) != 0;) {
            if (up.exists("fontlibs/fonts_en.gfx")) {
                load(up.filePath("fontlibs/fonts_en.gfx"));
                break;
            }
            if (!up.cdUp()) break;
        }
    }
    for (const auto& [path, movie] : movies_) {
        if (!movie) continue;
        auto add = [&](const QString& name, uint16_t id) {
            const auto c = movie->scene.characters.find(id);
            const auto* f = c == movie->scene.characters.end() ? nullptr : std::get_if<GfxFont>(&c->second.what);
            if (f && !f->glyphs.empty()) fonts_.emplace(name.toLower(), f);
        };
        for (const auto& [name, id] : movie->scene.exports) add(QString::fromStdString(name), id);
        for (const auto& [id, c] : movie->scene.characters)
            if (const auto* f = std::get_if<GfxFont>(&c.what)) add(QString::fromStdString(f->name), id);
    }
}

const GfxFont* Library::font(const QString& name, bool bold) {
    find_fonts();
    // locale.xml's FONTMAP phrases give the game's fonts for these names; all are kinds of one.
    auto pick = [&](const QString& n) -> const GfxFont* {
        const auto [from, to] = fonts_.equal_range(n.toLower());
        for (auto i = from; i != to; ++i) if (i->second->bold == bold) return i->second;
        return from == to ? nullptr : from->second;
    };
    if (const auto* f = pick(name)) return f;
    if (name.startsWith("$"))
        for (const char* n : {"$LU_Normalfont", "Arial Rounded MT Bold"}) if (const auto* f = pick(n)) return f;
    return nullptr;
}

Library::Font Library::font(Movie& movie, uint16_t id) {
    const auto found = movie.character(id);
    const auto* own = found.character ? std::get_if<GfxFont>(&found.character->what) : nullptr;
    if (own && !own->glyphs.empty()) return {own, own};
    const GfxFont* f = own ? font(QString::fromStdString(own->name), own->bold) : nullptr;
    if (!f) {
        // The import's name says which font it is.
        if (const auto i = movie.scene.imports.find(id); i != movie.scene.imports.end()) f = font(QString::fromStdString(i->second.second), false);
    }
    if (!f) f = font("$LU_Normalfont", false);
    return {f, own};
}

int Library::glyph(const GfxFont& font, char16_t code) {
    const auto at = std::find(font.codes.begin(), font.codes.end(), static_cast<uint16_t>(code));
    return at == font.codes.end() ? -1 : static_cast<int>(at - font.codes.begin());
}

const QPainterPath& Library::glyph_path(const GfxFont& font, int index) {
    auto [at, added] = glyphs_.try_emplace({&font, index});
    if (added && index >= 0 && index < static_cast<int>(font.glyphs.size())) at->second = outline_path(font.glyphs[static_cast<size_t>(index)]);
    return at->second;
}

// ---- timelines ----------------------------------------------------------------

static Instance make_instance(Movie& movie, const GfxPlacement& placement) {
    Instance out;
    const auto found = placement.character ? movie.character(*placement.character) : Movie::Found{};
    out.movie = found.movie;
    out.character = found.character;
    out.id = found.id;
    out.placement = placement;
    if (!found.character) return out;
    if (const auto* t = std::get_if<GfxTimeline>(&found.character->what)) {
        out.timeline = t;
        out.go_to(0);
        out.stopped = t->stops.count(0) || t->frames.size() < 2;
    } else if (const auto* b = std::get_if<GfxButton>(&found.character->what)) {
        int n = 0;
        for (const auto& part : b->parts)
            if (part.up) out.children.emplace(part.placement.depth * 100 + n++, make_instance(*found.movie, part.placement));
    }
    return out;
}

void Instance::go_to(size_t to) {
    frame = to;
    const auto& all = movie->frames(*timeline);
    const auto& now = all[std::min(to, all.size() - 1)];
    std::map<int, Instance> next;
    for (const auto& [depth, p] : now) {
        const auto old = children.find(depth);
        if (old != children.end() && old->second.placement.character == p.character) {
            old->second.placement = p;  // the same thing goes on with its own frame
            next.emplace(depth, std::move(old->second));
        } else {
            next.emplace(depth, make_instance(*movie, p));
        }
    }
    children = std::move(next);
}

void Instance::advance() {
    for (auto& [depth, child] : children) child.advance();
    if (!timeline || stopped) return;
    const size_t next = frame + 1 < timeline->frames.size() ? frame + 1 : 0;
    go_to(next);
    if (timeline->stops.count(next)) stopped = true;
}

// ---- drawing ------------------------------------------------------------------

namespace {

class Artist {
public:
    Artist(QPainter& painter, Library& l, double view_scale, const std::set<LayerPath>& hide)
        : painter_(&painter), library(l), scale(view_scale), hidden(hide) {}

    void draw(const Instance& i, const QTransform& outer, const GfxColorTransform& outer_color) {
        if (!i.visible || (!i.character && !i.text && i.children.empty() && i.drawn.empty() && i.picture.empty())) return;
        const QTransform m = i.placement.matrix ? transform(*i.placement.matrix) * outer : outer;
        const GfxColorTransform c = combined(i.placement.color, outer_color);
        if (c.multiply[3] <= 0 && c.add[3] <= 0) return;
        if (i.placement.filters && !i.placement.filters->empty()) return with_filters(i, m, c);
        draw_plain(i, m, c);
    }

    // Everything in a timeline, or all of a button
    void children(const Instance& i, const QTransform& m, const GfxColorTransform& c) {
        std::vector<int> clips;  // up to which depth each clip reaches
        for (const auto& [depth, child] : i.children) {
            while (!clips.empty() && depth > clips.back()) {
                p().restore();
                clips.pop_back();
            }
            path_.push_back(depth);
            if (hidden.count(path_)) {
            } else if (child.placement.clip) {
                p().save();
                p().setTransform({});
                p().setClipPath(outline(child, m), Qt::IntersectClip);
                clips.push_back(*child.placement.clip);
            } else if (child.mask) {
                p().save();
                p().setTransform({});
                p().setClipPath(outline(*child.mask, stage), Qt::IntersectClip);
                draw(child, m, c);
                p().restore();
            } else {
                draw(child, m, c);
            }
            path_.pop_back();
        }
        for (; !clips.empty(); clips.pop_back()) p().restore();
    }

    // What is under a point of the picture: the topmost thing in the topmost, by its depths
    std::optional<LayerPath> find(const Instance& i, const QTransform& m, QPointF at) {
        std::optional<LayerPath> best;
        std::vector<std::pair<int, bool>> clips;
        for (const auto& [depth, child] : i.children) {
            while (!clips.empty() && depth > clips.back().first) clips.pop_back();
            path_.push_back(depth);
            if (hidden.count(path_)) {
            } else if (child.placement.clip) {
                clips.emplace_back(*child.placement.clip, outline(child, m).contains(at));
            } else if (child.visible && (child.character || !child.children.empty() || !child.drawn.empty()) && std::all_of(clips.begin(), clips.end(), [](const auto& c) { return c.second; })) {
                if (child.timeline || !child.character || std::holds_alternative<GfxButton>(child.character->what)) {
                    const QTransform inside = child.placement.matrix ? transform(*child.placement.matrix) * m : m;
                    if (auto deeper = find(child, inside, at)) best = std::move(deeper);
                } else if (outline(child, m).contains(at)) {
                    best = path_;
                }
            }
            path_.pop_back();
        }
        return best;
    }

    // The box around a thing in the coordinates of what it is placed in
    static QRectF bounds(const Instance& i, const QTransform& outer) {
        const QTransform m = i.placement.matrix ? transform(*i.placement.matrix) * outer : outer;
        if (i.text) return m.mapRect(text_box(*i.text));
        if (!i.character) return inside(i, m);
        if (const auto* s = std::get_if<GfxShape>(&i.character->what)) return m.mapRect(rect_of(s->bounds));
        if (const auto* t = std::get_if<GfxStaticText>(&i.character->what)) return (transform(t->matrix) * m).mapRect(rect_of(t->bounds));
        if (const auto* t = std::get_if<GfxEditText>(&i.character->what)) return m.mapRect(text_box(*t));
        return inside(i, m);
    }

    QTransform stage;  // for masks, which stand anywhere

    // How large a text gets, without drawing it
    QSizeF measured(Movie& movie, const GfxEditText& t) {
        QSizeF out;
        edit_text(movie, t, {}, {}, &out);
        return out;
    }

private:
    QPainter& p() { return *painter_; }

    static QRectF inside(const Instance& i, const QTransform& m) {
        QRectF all;
        for (const GfxShape& s : i.drawn) all |= m.mapRect(rect_of(s.bounds));
        for (const auto& [depth, child] : i.children)
            if (!child.placement.clip) all |= bounds(child, m);
        return all;
    }

    static QRectF text_box(const GfxEditText& t) {
        return {QPointF(t.bounds.x_min / 20.0, t.bounds.y_min / 20.0), QPointF(t.bounds.x_max / 20.0, t.bounds.y_max / 20.0)};
    }

    // On a layer of its own, which then goes down with its shadow. Its color is changed after
    // that, as the game does it.
    void with_filters(const Instance& i, const QTransform& m, const GfxColorTransform& c) {
        QPainter& page = p();
        QImage layer(page.device()->width(), page.device()->height(), QImage::Format_ARGB32_Premultiplied);
        layer.fill(Qt::transparent);
        {
            QPainter own(&layer);
            own.setRenderHints(page.renderHints());
            painter_ = &own;
            draw_plain(i, m, {}, false);
            painter_ = &page;
        }
        const QImage done = tinted(filtered(layer, *i.placement.filters, scale), c);
        page.save();
        page.resetTransform();
        page.setCompositionMode(blend_mode(i.placement.blend));
        page.drawImage(0, 0, done);
        page.restore();
    }

    // The nine parts of a sprite with a scaling grid (GFxScale9GridInfo::Compute 0x006a58e0): the
    // corners keep the size they have without the sprite's own scale, the rest is stretched.
    struct Nine {
        struct Part { double from, to, scale, move; };
        QTransform sprite;
        std::array<Part, 3> x, y;
    };
    static std::optional<Nine> nine_parts(const Instance& i, const QTransform& m) {
        const QRectF b = inside(i, {}), g = rect_of(*i.character->scale9);
        if (b.isEmpty() || g.width() <= 0 || g.height() <= 0 || !m.isInvertible()) return {};
        const GfxMatrix own = i.placement.matrix.value_or(GfxMatrix{});
        auto axis = [](double b1, double b2, double g1, double g2, double stretch) {
            b1 = std::min(b1, g1 - 0.005);
            b2 = std::max(b2, g2 + 0.005);
            const double size = (b2 - b1) * std::max(stretch, 0.001);
            double first = (g1 - b1) / size, last = (b2 - g2) / size;
            if (const double sum = first + last + 0.05; first + last > 1) {
                first /= sum;
                last /= sum;
            }
            const double o1 = b1 + (b2 - b1) * first, o2 = b2 - (b2 - b1) * last;
            const double s1 = (o1 - b1) / (g1 - b1), s2 = (o2 - o1) / (g2 - g1), s3 = (b2 - o2) / (b2 - g2);
            return std::array<Nine::Part, 3>{{{-1e5, g1, s1, b1 - b1 * s1}, {g1, g2, s2, o1 - g1 * s2}, {g2, 1e5, s3, b2 - b2 * s3}}};
        };
        return Nine{m, axis(b.left(), b.right(), g.left(), g.right(), std::hypot(own.a, own.b)),
                    axis(b.top(), b.bottom(), g.top(), g.bottom(), std::hypot(own.c, own.d))};
    }

    void shape_in_nine(Movie& movie, const GfxShape& s, double ratio, const QTransform& m, const GfxColorTransform& c) {
        const Nine nine = *nine_;
        const QTransform in_sprite = m * nine.sprite.inverted();
        if (std::abs(in_sprite.m12()) > 1e-4 || std::abs(in_sprite.m21()) > 1e-4) return shape(movie, s, ratio, m, c);  // turned: left whole
        for (const auto& y : nine.y)
            for (const auto& x : nine.x) {
                const QTransform to = QTransform(x.scale, 0, 0, y.scale, x.move, y.move) * nine.sprite;
                p().save();
                const QRectF part(QPointF(x.from, y.from), QPointF(x.to, y.to));
                if (to.type() <= QTransform::TxScale) {  // on whole pixels, or a faint line shows at the cuts
                    const QRectF on_page = to.mapRect(part);
                    p().resetTransform();
                    p().setClipRect(QRect(QPoint(qRound(on_page.left()), qRound(on_page.top())),
                                          QPoint(qRound(on_page.right()) - 1, qRound(on_page.bottom()) - 1)), Qt::IntersectClip);
                } else {
                    p().setTransform(to);
                    p().setClipRect(part, Qt::IntersectClip);
                }
                shape(movie, s, ratio, in_sprite * to, c);
                p().restore();
            }
    }

    void draw_plain(const Instance& i, const QTransform& m, const GfxColorTransform& c, bool blend = true) {
        const auto mode = blend ? blend_mode(i.placement.blend) : QPainter::CompositionMode_SourceOver;
        const auto before = p().compositionMode();
        if (mode != QPainter::CompositionMode_SourceOver) p().setCompositionMode(mode);
        for (const GfxShape& s : i.drawn) drawn(i, s, m, c);
        if (!i.picture.empty() && i.movie)
            if (const auto image = i.movie->file_picture(i.picture)) {
                p().setTransform(m);
                p().drawImage(QPointF(0, 0), tinted(*image, c));
            }
        if (i.text) edit_text(*i.movie, *i.text, m, c);
        else if (!i.character) children(i, m, c);
        else if (const auto* s = std::get_if<GfxShape>(&i.character->what))
            nine_ ? shape_in_nine(*i.movie, *s, i.placement.ratio.value_or(0), m, c) : shape(*i.movie, *s, i.placement.ratio.value_or(0), m, c);
        else if (const auto* t = std::get_if<GfxStaticText>(&i.character->what)) static_text(*i.movie, *t, m, c);
        else if (const auto* e = std::get_if<GfxEditText>(&i.character->what)) edit_text(*i.movie, *e, m, c);
        else {
            const auto outside = nine_;
            if (i.character->scale9)
                if (auto own = nine_parts(i, m)) nine_ = own;
            children(i, m, c);
            nine_ = outside;
        }
        p().setCompositionMode(before);
    }

    // A clip's shape on the page
    QPainterPath outline(const Instance& i, const QTransform& outer) {
        QPainterPath out;
        const QTransform m = i.placement.matrix ? transform(*i.placement.matrix) * outer : outer;
        for (const GfxShape& s : i.drawn)
            for (const GfxLayer& l : s.layers)
                if (l.fill >= 0) out.addPath(m.map(outline_path(l.outlines)));
        if (i.text) {
            QPainterPath box;
            box.addRect(text_box(*i.text));
            return m.map(box);
        }
        if (!i.character) {
            for (const auto& [depth, child] : i.children) out.addPath(outline(child, m));
        } else if (const auto* s = std::get_if<GfxShape>(&i.character->what)) {
            for (const GfxLayer& l : s->layers)
                if (l.fill >= 0) out.addPath(m.map(layer_path(*i.movie, *s, l, i.placement.ratio.value_or(0))));
        } else if (const auto* t = std::get_if<GfxEditText>(&i.character->what)) {
            QPainterPath box;
            box.addRect(text_box(*t));
            out = m.map(box);
        } else if (const auto* fixed = std::get_if<GfxStaticText>(&i.character->what)) {
            QPainterPath box;
            box.addRect(rect_of(fixed->bounds));
            out = (transform(fixed->matrix) * m).map(box);
        } else {
            for (const auto& [depth, child] : i.children) out.addPath(outline(child, m));
        }
        return out;
    }

    static QPainterPath layer_path(Movie& movie, const GfxShape& s, const GfxLayer& l, double ratio) {
        return s.morph && ratio > 0 ? outline_path(l.outlines, &l.end, ratio) : movie.path(l);
    }

    // What a script drew. Its pictures are files, and its outlines need not be closed.
    void drawn(const Instance& i, const GfxShape& s, const QTransform& m, const GfxColorTransform& c) {
        for (const GfxLayer& l : s.layers) {
            const QPainterPath path = outline_path(l.outlines);
            if (l.fill < 0 || l.fill >= static_cast<int>(s.fills.size()) || s.fills[static_cast<size_t>(l.fill)].kind != GfxFill::Kind::Bitmap) continue;
            const GfxFill& f = s.fills[static_cast<size_t>(l.fill)];
            const auto image = f.bitmap < i.pictures.size() && i.movie ? i.movie->file_picture(i.pictures[f.bitmap]) : std::nullopt;
            if (!image) continue;
            p().setTransform(m);
            QBrush brush(tinted(*image, c));
            brush.setTransform(transform(f.matrix));
            p().fillPath(path, brush);
        }
        if (!i.movie) return;
        GfxShape rest = s;
        std::erase_if(rest.layers, [&](const GfxLayer& l) { return l.fill >= 0 && s.fills[static_cast<size_t>(l.fill)].kind == GfxFill::Kind::Bitmap; });
        shape(*i.movie, rest, 0, m, c, false);
    }
    void shape(Movie& movie, const GfxShape& s, double ratio, const QTransform& m, const GfxColorTransform& c, bool kept = true) {
        p().setTransform(m);
        for (const GfxLayer& l : s.layers) {
            const QPainterPath path = kept ? layer_path(movie, s, l, ratio) : outline_path(l.outlines);
            if (l.fill >= 0 && l.fill < static_cast<int>(s.fills.size())) {
                const auto at = static_cast<size_t>(l.fill);
                fill(movie, s.morph && ratio > 0 ? mix(s.fills[at], s.end_fills[at], ratio) : s.fills[at], path, c);
            } else if (l.line >= 0 && l.line < static_cast<int>(s.lines.size())) {
                const auto at = static_cast<size_t>(l.line);
                GfxLine line = s.lines[at];
                if (s.morph && ratio > 0) {
                    line.width = mix(line.width, s.end_lines[at].width, ratio);
                    line.color = mix(line.color, s.end_lines[at].color, ratio);
                }
                // At least one pixel of the screen
                const double scale = std::sqrt(std::abs(m.determinant()));
                QPen pen(color(line.color, c), std::max(line.width, scale > 0 ? 1 / scale : 1.0));
                pen.setCapStyle(line.cap == GfxLine::Cap::Butt ? Qt::FlatCap : line.cap == GfxLine::Cap::Square ? Qt::SquareCap : Qt::RoundCap);
                pen.setJoinStyle(line.join == GfxLine::Join::Bevel ? Qt::BevelJoin : line.join == GfxLine::Join::Miter ? Qt::SvgMiterJoin : Qt::RoundJoin);
                pen.setMiterLimit(line.miter);
                p().strokePath(path, pen);
            }
        }
    }

    void fill(Movie& movie, const GfxFill& f, const QPainterPath& path, const GfxColorTransform& c) {
        if (f.kind == GfxFill::Kind::Solid) return p().fillPath(path, color(f.color, c));
        const QTransform own = transform(f.matrix);
        if (!own.isInvertible()) return;
        if (f.kind == GfxFill::Kind::Bitmap) {
            const auto picture = movie.picture(f.bitmap);
            const auto found = movie.character(f.bitmap);
            const auto* b = found.character ? std::get_if<GfxBitmap>(&found.character->what) : nullptr;
            if (!picture || picture->isNull() || !b) return p().fillPath(path, QColor(255, 0, 255, 70));  // a picture that is not there
            // The file is stretched to the size the movie gives.
            const QTransform stretch = QTransform::fromScale(b->width > 0 ? b->width / picture->width() : 1, b->height > 0 ? b->height / picture->height() : 1);
            const QImage image = tinted(*picture, c);
            p().setRenderHint(QPainter::SmoothPixmapTransform, f.smooth);
            if (f.repeat) {
                QBrush brush(image);
                brush.setTransform(stretch * own);
                p().fillPath(path, brush);
            } else {
                p().save();
                p().setClipPath(path, Qt::IntersectClip);
                p().setTransform(stretch * own, true);
                p().drawImage(QPointF(0, 0), image);
                p().restore();
            }
            return;
        }
        QGradientStops stops;
        for (const auto& s : f.stops) stops << QGradientStop(s.at, color(s.color, c));
        QLinearGradient linear(-kGradient, 0, kGradient, 0);
        QRadialGradient radial(QPointF(0, 0), kGradient, QPointF(f.focal * kGradient * 0.99, 0));
        QGradient& g = f.kind == GfxFill::Kind::Linear ? static_cast<QGradient&>(linear) : static_cast<QGradient&>(radial);
        g.setStops(stops);
        g.setSpread(f.spread == GfxFill::Spread::Reflect ? QGradient::ReflectSpread : f.spread == GfxFill::Spread::Repeat ? QGradient::RepeatSpread : QGradient::PadSpread);
        QBrush brush(g);
        brush.setTransform(own);
        p().fillPath(path, brush);
    }

    void glyph(const GfxFont& font, int index, double x, double y, double size, const QTransform& m, const QColor& c) {
        p().setTransform(QTransform(size, 0, 0, size, x, y) * m);
        p().fillPath(library.glyph_path(font, index), c);
    }

    void static_text(Movie& movie, const GfxStaticText& t, const QTransform& outer, const GfxColorTransform& c) {
        const QTransform m = transform(t.matrix) * outer;
        for (const auto& run : t.runs) {
            const auto font = library.font(movie, run.font);
            double x = run.x;
            for (const auto& g : run.glyphs) {
                int index = static_cast<int>(g.index);
                if (font.outlines && font.own && font.outlines != font.own)  // the same letter in the other font
                    index = g.index < font.own->codes.size() ? Library::glyph(*font.outlines, font.own->codes[g.index]) : -1;
                if (font.outlines && index >= 0) glyph(*font.outlines, index, x, run.y, run.height, m, color(run.color, c));
                x += g.advance;
            }
        }
    }

    struct Letter { QChar c; const GfxFont* font; int glyph; double size, advance; QColor color; };

    // Laid out here: the game's own line breaks and spacing can differ a little.
    void edit_text(Movie& movie, const GfxEditText& t, const QTransform& m, const GfxColorTransform& c, QSizeF* only_measure = nullptr) {
        const QRectF box = text_box(t);
        p().save();
        p().setTransform(m);
        if ((t.flags & GfxEditText::Border) && !only_measure) {
            p().setPen(QPen(color({0, 0, 0, 255}, c), 0));
            p().setBrush(color({255, 255, 255, 255}, c));
            p().drawRect(box);
        }
        const std::string source = library.document ? library.document->resolved(t.text.value_or(""), library.language) : t.text.value_or("");
        if (source.empty()) return p().restore();
        p().setClipRect(box, Qt::IntersectClip);

        const auto base = library.font(movie, t.font.value_or(0));
        const GfxColor own_color = t.color.value_or(GfxColor{0, 0, 0, 255});
        const double own_size = t.height / 20.0;
        const auto layout = t.layout.value_or(GfxEditText::Layout{});
        struct Paragraph { Qt::Alignment align; std::vector<Letter> letters; };
        std::vector<Paragraph> paragraphs;
        const Qt::Alignment own_align = layout.align == 1 ? Qt::AlignRight : layout.align == 2 ? Qt::AlignHCenter : Qt::AlignLeft;
        auto letters = [&](Paragraph& to, const QString& text, const GfxFont* font, double size, const QColor& ink, double spacing) {
            for (QChar ch : (t.flags & GfxEditText::Password) ? QString(text.size(), '*') : text) {
                const int g = font ? Library::glyph(*font, ch.unicode()) : -1;
                const double advance = g >= 0 && static_cast<size_t>(g) < font->advances.size() ? font->advances[static_cast<size_t>(g)] * size : size * 0.5;
                to.letters.push_back({ch, font, g, size, advance + spacing, ink});
            }
        };
        if (t.flags & GfxEditText::Html) read_html(QString::fromStdString(source), base.outlines, own_color, own_size, own_align, c, paragraphs, letters);
        else
            for (const QString& line : QString::fromStdString(source).split(QRegularExpression("\\r\\n|\\r|\\n"))) {
                paragraphs.push_back({own_align, {}});
                letters(paragraphs.back(), line, base.outlines, own_size, color(own_color, c), 0);
            }

        const double indent = layout.indent / 20.0;
        const double left = box.left() + 2 + layout.left_margin / 20.0, right = box.right() - 2 - layout.right_margin / 20.0;
        double y = box.top() + 2;
        for (const Paragraph& par : paragraphs) {
            // Lines, broken at spaces
            std::vector<std::span<const Letter>> lines;
            size_t from = 0, space = 0;
            double width = 0;
            if (t.flags & GfxEditText::WordWrap)
                for (size_t i = 0; i < par.letters.size(); ++i) {
                    width += par.letters[i].advance;
                    if (par.letters[i].c == ' ') space = i + 1;
                    if (width <= right - left - indent || i == from || par.letters[i].c == ' ') continue;
                    const size_t cut = space > from ? space : i;
                    lines.emplace_back(par.letters.data() + from, cut - from);
                    from = cut;
                    width = 0;
                    for (size_t k = from; k <= i; ++k) width += par.letters[k].advance;
                }
            lines.emplace_back(par.letters.data() + from, par.letters.size() - from);
            for (const auto& line : lines) {
                double size = line.empty() ? own_size : 0, total = 0;
                const GfxFont* font = base.outlines;
                for (const Letter& l : line) {
                    size = std::max(size, l.size);
                    total += l.advance;
                    if (l.font) font = l.font;
                }
                const double ascent = (font && font->ascent > 0 ? font->ascent : 0.9) * size, descent = (font && font->ascent > 0 ? font->descent : 0.2) * size;
                if (only_measure) {
                    *only_measure = {std::max(only_measure->width(), total), y - box.top() - 2 + ascent + descent};
                    y += ascent + descent + layout.leading / 20.0;
                    continue;
                }
                double x = left + indent;
                if (par.align & Qt::AlignHCenter) x = (left + right - total) / 2;
                else if (par.align & Qt::AlignRight) x = right - total;
                for (const Letter& l : line) {
                    if (l.font && l.glyph >= 0) {
                        glyph(*l.font, l.glyph, x, y + ascent, l.size, m, l.color);
                    } else if (!l.c.isSpace()) {
                        p().setTransform(m);
                        QFont f("sans-serif");
                        f.setPixelSize(std::max(1, static_cast<int>(l.size)));
                        p().setFont(f);
                        p().setPen(l.color);
                        p().drawText(QPointF(x, y + ascent), QString(l.c));
                    }
                    x += l.advance;
                }
                y += ascent + descent + layout.leading / 20.0;
            }
        }
        p().restore();
    }

    // Flash's own little HTML. Qt reads the same tags; sizes and faces are taken from the source,
    // since Qt has its own idea of them.
    template <class Paragraphs, class Letters>
    void read_html(const QString& html, const GfxFont* base, const GfxColor& own_color, double own_size, Qt::Alignment own_align,
                   const GfxColorTransform& c, Paragraphs& paragraphs, const Letters& letters) {
        struct Style { const GfxFont* font; double size; GfxColor color; double spacing; bool bold; QString face; };
        std::vector<Style> styles{{base, own_size, own_color, 0, false, {}}};
        static const QRegularExpression tag("<(/?)([a-zA-Z0-9]+)([^>]*)>"), attribute("([a-zA-Z]+)\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)");
        std::vector<QString> open;
        auto say = [&](const QString& raw) {
            if (raw.isEmpty()) return;
            QTextDocument decode;
            decode.setHtml("<pre>" + raw + "</pre>");  // entities
            if (paragraphs.empty()) paragraphs.push_back({own_align, {}});
            const Style& s = styles.back();
            letters(paragraphs.back(), decode.toPlainText(), s.font, s.size, ::gfx_editor::color(s.color, c), s.spacing);
        };
        qsizetype from = 0;
        for (auto it = tag.globalMatch(html); it.hasNext();) {
            const auto t = it.next();
            say(html.mid(from, t.capturedStart() - from));
            from = t.capturedEnd();
            const QString name = t.captured(2).toLower();
            if (t.captured(1) == "/") {
                const auto at = std::find(open.rbegin(), open.rend(), name);
                if (at == open.rend()) continue;
                const auto keep = static_cast<size_t>(open.rend() - at) - 1;
                open.resize(keep);
                styles.resize(keep + 1);
                continue;
            }
            QHash<QString, QString> has;
            for (auto a = attribute.globalMatch(t.captured(3)); a.hasNext();) {
                const auto m = a.next();
                QString v = m.captured(2);
                if (v.startsWith('"') || v.startsWith('\'')) v = v.mid(1, v.size() - 2);
                has.insert(m.captured(1).toLower(), v);
            }
            if (name == "p" || name == "li") {
                const QString align = has.value("align").toLower();
                paragraphs.push_back({align == "center" ? Qt::AlignHCenter : align == "right" ? Qt::AlignRight : align.isEmpty() ? own_align : Qt::AlignLeft, {}});
            }
            if (name == "br") {
                paragraphs.push_back({paragraphs.empty() ? own_align : paragraphs.back().align, {}});
                continue;
            }
            if (t.captured(3).endsWith('/')) continue;
            Style s = styles.back();
            if (name == "b") s.bold = true;
            if (name == "font") {
                if (has.contains("face")) s.face = has.value("face");
                if (has.contains("size")) s.size = has.value("size").toDouble();
                if (has.contains("letterspacing")) s.spacing = has.value("letterspacing").toDouble();
                const QColor q(has.value("color"));
                if (has.contains("color") && q.isValid()) s.color = {static_cast<uint8_t>(q.red()), static_cast<uint8_t>(q.green()), static_cast<uint8_t>(q.blue()), 255};
            }
            if (name == "b" || !s.face.isEmpty())
                if (const GfxFont* f = library.font(s.face.isEmpty() ? QString("$LU_Boldfont") : s.face, s.bold)) s.font = f;
            open.push_back(name);
            styles.push_back(s);
        }
        say(html.mid(from));
    }

    QPainter* painter_;
    Library& library;
    const double scale;                 // pixels per unit of the stage
    const std::set<LayerPath>& hidden;
    LayerPath path_;                    // of what is being drawn
    std::optional<Nine> nine_;          // of the nearest sprite above that has a grid
};

} // namespace

// ---- the view -----------------------------------------------------------------

MovieView::MovieView(QWidget* parent) : QWidget(parent), library_(std::make_unique<Library>()) {
    setMinimumSize(320, 240);
    setMouseTracking(true);
    connect(&timer_, &QTimer::timeout, this, &MovieView::step);
}

void MovieView::step() {
    if (player_) {
        player_->advance();
        after_frame();
        return refresh();
    }
    root_.advance();
    frame_ = root_.frame;
    emit frame_changed(static_cast<int>(frame_));
    update();
}

void MovieView::refresh() {
    if (!player_) return;
    root_ = seen(player_->root());
    frame_ = root_.frame;
    if (player_->log().size() != said_) {
        said_ = player_->log().size();
        emit script_log();
    }
    emit frame_changed(static_cast<int>(frame_));
    update();
}

void MovieView::set_running(bool on) {
    player_.reset();
    said_ = 0;
    marked_.reset();
    if (!on || !movie_ || !document_) {
        restart();
        emit frame_changed(0);
        return update();
    }
    sprite_.reset();
    GfxHost host;
    host.load = [this](const std::string& name, const std::string& from) -> std::optional<GfxHost::File> {
        const QString url = QString::fromStdString(name);
        QString found;
        if (url.endsWith(".swf", Qt::CaseInsensitive) || url.endsWith(".gfx", Qt::CaseInsensitive)) {
            for (const QString& path : Library::named(QString::fromStdString(from), url)) if (found.isEmpty()) found = Library::find_movie(path);
            if (!found.isEmpty()) library_->load(found);  // its scripts name pictures in it at once
        } else {
            found = Document::find_beside(QString::fromStdString(from), name);  // XML and others
        }
        if (!found.isEmpty()) {
            const QByteArray data = bytes_in(found);
            return GfxHost::File{found.toStdString(), {data.begin(), data.end()}};
        }
        return std::nullopt;
    };
    host.call = [this](const std::string& name, const std::vector<GfxValue>& arguments) {
        return player_ && game_ ? game_->answer(*player_, name, arguments, [this](const std::string& id) { return document_->phrase(id, library_->language); }) : GfxValue();
    };
    host.picture_size = [this](const std::string& name, const std::string& from) -> std::optional<std::pair<double, double>> {
        Movie* m = library_->load(QString::fromStdString(from));
        const auto image = m ? m->file_picture(name) : std::nullopt;
        if (!image) return std::nullopt;
        return std::pair<double, double>(image->width(), image->height());
    };
    host.measure = [this](const GfxNode& node) { return text_size(node); };
    player_ = std::make_unique<GfxPlayer>(std::move(host));
    if (!player_->open(movie_->path_.toStdString(), document_->movie())) {
        player_.reset();
        return restart();
    }
    if (player_->fits_itself()) player_->resize(1280, 960);
    timer_.setInterval(player_->frames_per_second() > 0 ? std::max(10, static_cast<int>(1000 / player_->frames_per_second())) : 33);
    refresh();
}

// The game does this in every frame: windows come and go with its state.
void MovieView::after_frame() {
    // Once the windows are there the game tells them about the player
    if (game_ && player_->frames_run() == 12 && !game_states().isEmpty())
        for (const auto& [name, arguments] : game_->messages(*player_)) player_->call("_global.sendUIMessage", {name, arguments});
    if (!player_->get("processGameStateChanges").is_undefined()) player_->call("processGameStateChanges", {false});
}

QStringList MovieView::game_states() const {
    QStringList out;
    if (!movie_ || QFileInfo(movie_->path_).completeBaseName().compare("hud", Qt::CaseInsensitive) != 0) return out;
    const QString xml = QString::fromUtf8(bytes_in(Document::find_beside(movie_->path_, "hud.xml")));
    static const QRegularExpression state("<gameState>\\s*(\\w+)");
    for (auto it = state.globalMatch(xml); it.hasNext();)
        if (const QString s = it.next().captured(1); s != "ALL" && !out.contains(s)) out << s;
    out.sort(Qt::CaseInsensitive);
    return out;
}

void MovieView::set_game_state(const QString& state) {
    if (!player_ || !game_) return;
    game_->state = state.toStdString();
    set_running(true);  // from the start: some windows only look at the state when they load
}

std::vector<GfxPlayer::Callable> MovieView::messages() {
    std::vector<GfxPlayer::Callable> out;
    if (!player_) return out;
    // Where the interface's own manager of messages has them
    const GfxValue all = player_->get("_global.UIManagerSWF.app.communicationManager.messageListeners");
    for (const std::string& name : player_->members(all)) {
        GfxPlayer::Callable c{name, {"args"}, {}};
        const GfxValue windows = player_->member(all, name);
        for (const std::string& window : player_->members(windows)) {
            const GfxValue list = player_->member(windows, window);
            for (const std::string& i : player_->members(list))
                if (const auto f = player_->describe(player_->member(list, i)))
                    for (const std::string& m : f->members)
                        if (std::find(c.members.begin(), c.members.end(), m) == c.members.end()) c.members.push_back(m);
        }
        out.push_back(std::move(c));
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    return out;
}

// A text field as it is now
static GfxEditText field_now(const GfxNode& n) {
    GfxEditText f = *n.field();
    if (!n.text) return f;
    const GfxTextState& t = *n.text;
    auto flag = [&](uint16_t bit, bool on) { f.flags = static_cast<uint16_t>(on ? f.flags | bit : f.flags & ~bit); };
    f.text = t.text;
    flag(GfxEditText::Html, t.html);
    if (t.multiline) flag(GfxEditText::Multiline, *t.multiline);
    if (t.word_wrap) flag(GfxEditText::WordWrap, *t.word_wrap);
    if (t.color) f.color = *t.color;
    if (t.size) f.height = static_cast<uint16_t>(std::clamp(*t.size, 0.0, 3000.0) * 20);
    if (t.align) {
        if (!f.layout) f.layout.emplace();
        f.layout->align = *t.align == "right" ? 1 : *t.align == "center" ? 2 : *t.align == "justify" ? 3 : 0;
    }
    return f;
}

std::pair<double, double> MovieView::text_size(const GfxNode& node) {
    Movie* m = node.movie ? library_->load(QString::fromStdString(node.movie->path)) : nullptr;
    if (!m || !node.field()) return {0, 0};
    QImage none(1, 1, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&none);
    const QSizeF s = Artist(p, *library_, 1, hidden_).measured(*m, field_now(node));
    return {s.width(), s.height()};
}

// The player's thing as something to draw
Instance MovieView::seen(const GfxNode& n) {
    Instance out;
    out.movie = n.movie ? library_->load(QString::fromStdString(n.movie->path)) : nullptr;
    if (!out.movie) out.movie = movie_;
    out.id = n.id;
    out.frame = n.frame;
    out.visible = n.visible && !n.is_mask;
    out.placement = n.placement;
    out.placement.matrix = n.matrix();
    out.placement.color = n.color;
    out.placement.name = n.name;
    if (n.whole) {
        out.timeline = &out.movie->scene.root;
    } else if (n.character) {
        const auto c = out.movie->scene.characters.find(n.id);
        if (c != out.movie->scene.characters.end()) out.character = &c->second;
        if (out.character) out.timeline = std::get_if<GfxTimeline>(&out.character->what);
    }
    if (n.field() && (n.text || n.made_field)) {
        out.text = field_now(n);
        const GfxBox b = player_->text_box(n);
        out.text->bounds = {static_cast<int32_t>(b.x0 * 20), static_cast<int32_t>(b.x1 * 20), static_cast<int32_t>(b.y0 * 20), static_cast<int32_t>(b.y1 * 20)};
    }
    out.drawn = n.drawn;
    out.pictures = n.pictures;
    out.picture = n.picture;
    if (const auto* b = out.character ? std::get_if<GfxButton>(&out.character->what) : nullptr) {
        int at = 0;
        for (const auto& part : b->parts)
            if (n.button == 2 ? part.down : n.button == 1 ? part.over : part.up) out.children.emplace(part.placement.depth * 100 + at++, make_instance(*out.movie, part.placement));
    }
    constexpr int kTimeline = 16384;  // so that depths are the same with and without scripts
    for (const auto& [depth, child] : n.children) out.children.emplace(depth + kTimeline, seen(*child));
    if (n.mask) {
        out.mask = std::make_shared<Instance>(seen(*n.mask));
        QTransform m = transform(n.mask->matrix());
        for (const GfxNode* up = n.mask->parent; up; up = up->parent) m *= transform(up->matrix());
        out.mask->placement.matrix = GfxMatrix{m.m11(), m.m12(), m.m21(), m.m22(), m.dx(), m.dy()};
    }
    return out;
}

void MovieView::show_document(const Document& document, const std::string& language, bool keep_frame) {
    const size_t frame = keep_frame ? frame_ : 0;
    if (!keep_frame) hidden_.clear();
    marked_.reset();
    root_ = {};
    const bool was_running = keep_frame && player_;
    player_.reset();
    document_ = document.is_open() ? &document : nullptr;
    library_ = std::make_unique<Library>();
    library_->language = language;
    movie_ = document.is_open() ? library_->open(document) : nullptr;
    if (!keep_frame) sprite_.reset();
    if (was_running) return set_running(true);
    restart();
    set_frame(frame);
}

void MovieView::show_sprite(std::optional<uint16_t> id) {
    player_.reset();
    sprite_ = id;
    hidden_.clear();
    marked_.reset();
    restart();
    emit frame_changed(0);
    update();
}

void MovieView::restart() {
    root_ = {};
    frame_ = 0;
    if (!movie_) return;
    if (sprite_) {
        GfxPlacement p;
        p.character = *sprite_;
        root_ = make_instance(*movie_, p);
    } else {
        root_.movie = movie_;
        root_.timeline = &movie_->scene.root;
        root_.go_to(0);
        root_.stopped = movie_->scene.root.stops.count(0);
    }
    timer_.setInterval(movie_->scene.frames_per_second > 0 ? std::max(10, static_cast<int>(1000 / movie_->scene.frames_per_second)) : 33);
}

size_t MovieView::frame_count() const { return root_.timeline ? std::max<size_t>(1, root_.timeline->frames.size()) : 1; }

void MovieView::set_frame(size_t frame) {
    if (!movie_ || player_) return update();  // scripts decide where it goes
    frame = std::min(frame, frame_count() - 1);
    if (frame < frame_) restart();
    // As the game gets there, so that everything inside is at its own frame. Without the stops of
    // this timeline: the frame was asked for.
    while (frame_ < frame) {
        for (auto& [depth, child] : root_.children) child.advance();
        root_.go_to(++frame_);
    }
    emit frame_changed(static_cast<int>(frame_));
    update();
}

void MovieView::set_playing(bool on) {
    if (on) {
        root_.stopped = false;
        timer_.start();
    } else {
        timer_.stop();
    }
}

// A movie that fits itself to the game's window gets one of 1280 by 960.
QRectF MovieView::stage_box() const { return rect_of(player_ ? player_->stage() : movie_->scene.stage); }

QTransform MovieView::stage_transform(QSizeF room) const {
    const QRectF stage = stage_box();
    const double scale = stage.isEmpty() ? 1 : std::min(room.width() / stage.width(), room.height() / stage.height());
    QTransform m;
    m.translate(room.width() / 2, room.height() / 2);
    m.scale(scale, scale);
    if (!sprite_) m.translate(-stage.center().x(), -stage.center().y());  // a sprite's own middle is where it is placed
    return m;
}

void MovieView::draw(QPainter& p, QSizeF room) {
    if (!movie_) return;
    const QRectF stage = stage_box();
    if (stage.isEmpty()) return;
    const QTransform m = stage_transform(room);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (!sprite_) {
        const auto& b = movie_->scene.background;
        p.fillRect(m.mapRect(stage), QColor(b[0], b[1], b[2]));
        p.setClipRect(m.mapRect(stage));
    }
    Artist artist(p, *library_, m.m11(), hidden_);
    artist.stage = m;
    artist.children(root_, m, {});
}

std::vector<MovieView::Layer> MovieView::layers() const {
    std::vector<Layer> out;
    auto add = [&](const auto& self, const Instance& i, std::vector<Layer>& to) -> void {
        for (const auto& [depth, child] : i.children) {
            Layer l;
            l.depth = depth;
            l.name = QString::fromStdString(child.placement.name);
            l.mask = child.placement.clip.has_value();
            if (!child.character && !child.text) {
                l.what = player_ ? child.timeline ? "Loaded movie" : "Made by a script" : "Missing";
            } else if (const auto* t = child.text ? &*child.text : std::get_if<GfxEditText>(&child.character->what)) {
                QString text = QString::fromStdString(library_->document ? library_->document->resolved(t->text.value_or(""), library_->language) : t->text.value_or(""));
                text = text.remove(QRegularExpression("<[^>]*>")).simplified();
                l.what = "Text" + (text.isEmpty() ? QString() : " \"" + (text.size() > 40 ? text.left(40) + "…" : text) + "\"");
            } else {
                l.what = std::holds_alternative<GfxStaticText>(child.character->what) ? "Fixed text"
                       : std::holds_alternative<GfxButton>(child.character->what)     ? "Button"
                       : child.timeline                                               ? "Sprite"
                                                                                      : "Shape";
                l.what += QString(" %1").arg(child.id);
            }
            self(self, child, l.inside);
            to.push_back(std::move(l));
        }
    };
    add(add, root_, out);
    return out;
}

void MovieView::set_hidden(std::set<LayerPath> hidden) {
    hidden_ = std::move(hidden);
    update();
}

void MovieView::set_marked(std::optional<LayerPath> path) {
    marked_ = std::move(path);
    update();
}

std::optional<LayerPath> MovieView::layer_at(QPointF at, QSizeF room) {
    if (!movie_) return {};
    QImage none(1, 1, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&none);
    const QTransform m = stage_transform(room);
    return Artist(p, *library_, m.m11(), hidden_).find(root_, m, at);
}

void MovieView::mouseMoveEvent(QMouseEvent* event) {
    if (!player_ || !movie_) return;
    const QPointF at = stage_transform(size()).inverted().map(event->position());
    player_->mouse_move(at.x(), at.y());
    refresh();
}

void MovieView::mouseReleaseEvent(QMouseEvent* event) {
    if (!player_ || event->button() != Qt::LeftButton) return;
    player_->mouse_button(false);
    refresh();
}

void MovieView::mousePressEvent(QMouseEvent* event) {
    if (player_ && event->button() == Qt::LeftButton) {
        player_->mouse_button(true);
        return refresh();
    }
    if (event->button() == Qt::LeftButton) emit layer_clicked(layer_at(event->position(), size()).value_or(LayerPath{}));
}

void MovieView::paintEvent(QPaintEvent*) {
    // Drawn on an image: Qt's blend modes need one, and it looks the same everywhere.
    QPainter p(this);
    p.drawImage(0, 0, render(size()));
    if (!marked_ || !movie_) return;
    const Instance* i = &root_;
    QTransform m = stage_transform(size());
    QRectF box;
    for (int depth : *marked_) {
        const auto at = i->children.find(depth);
        if (at == i->children.end()) return;
        i = &at->second;
        box = Artist::bounds(*i, m);
        if (i->placement.matrix) m = transform(*i->placement.matrix) * m;
    }
    p.setPen(QPen(Qt::black, 3));
    p.drawRect(box);
    p.setPen(QPen(QColor(255, 210, 60), 1));
    p.drawRect(box);
}

// ---- pictures for models ---------------------------------------------------------

StillMovie::StillMovie(const QString& path) : library_(std::make_unique<Library>()) {
    movie_ = library_->load(path);
    if (movie_) root_ = start(*movie_);
}

StillMovie::~StillMovie() = default;

Instance StillMovie::start(Movie& movie) {
    Instance root;
    root.movie = &movie;
    root.timeline = &movie.scene.root;
    root.go_to(0);
    return root;
}

Instance* StillMovie::find(const QString& name) {
    Instance* at = &root_;
    for (const QString& part : name.split('/')) {
        Instance* next = nullptr;
        for (auto& [depth, child] : at->children)
            if (child.placement.name == part.toStdString()) next = &child;
        if (!next) return nullptr;
        at = next;
    }
    return at;
}

bool StillMovie::load_into(const QString& name, const QString& path) {
    Instance* at = find(name);
    Movie* other = at ? library_->load(path) : nullptr;
    if (!other) return false;
    at->children = start(*other).children;
    return true;
}

bool StillMovie::set_color(const QString& name, const QColor& color) {
    Instance* at = find(name);
    if (!at) return false;
    GfxColorTransform c;
    c.multiply = {0, 0, 0, 1};
    c.add = {static_cast<double>(color.red()), static_cast<double>(color.green()), static_cast<double>(color.blue()), 0};
    at->placement.color = c;
    return true;
}

bool StillMovie::remove(const QString& name) {
    const qsizetype cut = name.lastIndexOf('/');
    Instance* parent = cut < 0 ? &root_ : find(name.left(cut));
    if (!parent) return false;
    return std::erase_if(parent->children, [&](const auto& c) { return c.second.placement.name == name.mid(cut + 1).toStdString(); }) > 0;
}

QImage StillMovie::picture(QSize size) const {
    QImage image(size.expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    const QRectF stage = movie_ ? rect_of(movie_->scene.stage) : QRectF();
    if (stage.isEmpty()) return image;
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QTransform m = QTransform::fromTranslate(-stage.x(), -stage.y()) * QTransform::fromScale(image.width() / stage.width(), image.height() / stage.height());
    Artist(p, *library_, m.m11(), {}).children(root_, m, {});
    p.end();
    return image;
}

QImage MovieView::render(QSize size) {
    QImage image(size.expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(96, 100, 106));
    QPainter p(&image);
    draw(p, size);
    return image;
}

} // namespace gfx_editor
