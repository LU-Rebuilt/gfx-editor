#include "movie_view.h"

#include "scaleform/gfx/gfx_reader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPaintEvent>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <algorithm>
#include <cmath>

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

} // namespace

// ---- movies -------------------------------------------------------------------

Movie::Movie(Library& l, QString path, GfxScene s) : library(l), path_(std::move(path)), scene(std::move(s)) {}

Movie::Found Movie::character(uint16_t id) {
    if (const auto c = scene.characters.find(id); c != scene.characters.end()) return {this, &c->second, id};
    const auto import = scene.imports.find(id);
    if (import == scene.imports.end()) return {};
    // "gfxfontlib.swf" is there as gfxfontlib.gfx.
    const QString url = QString::fromStdString(import->second.first).replace('\\', '/');
    const QFileInfo named(QFileInfo(path_).absoluteDir().filePath(url));
    Movie* other = library.load(named.path() + "/" + named.completeBaseName() + ".gfx");
    if (!other) other = library.load(named.filePath());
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

Movie* Library::load(const QString& path) {
    const QFileInfo wanted(path);
    const auto known = movies_.find(wanted.absoluteFilePath().toLower());
    if (known != movies_.end()) return known->second.get();
    auto& m = movies_[wanted.absoluteFilePath().toLower()];
    // Any case, and for the shared movies any folder above
    for (QDir dir = wanted.absoluteDir();;) {
        for (const QString& name : dir.entryList({"*.gfx", "*.swf"}, QDir::Files)) {
            if (name.compare(wanted.fileName(), Qt::CaseInsensitive) != 0) continue;
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly)) return nullptr;
            const QByteArray data = file.readAll();
            try {
                m = std::make_unique<Movie>(*this, dir.filePath(name),
                    gfx_scene(gfx_parse({reinterpret_cast<const uint8_t*>(data.constData()), static_cast<size_t>(data.size())})));
            } catch (const std::exception&) {}
            return m.get();
        }
        // Not above the folder of the open movie's client part
        if (dir.dirName().compare("res", Qt::CaseInsensitive) == 0 || !dir.cdUp()) return nullptr;
    }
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
    Artist(QPainter& painter, Library& l) : p(painter), library(l) {}

    void draw(const Instance& i, const QTransform& outer, const GfxColorTransform& outer_color) {
        if (!i.character) return;
        const QTransform m = i.placement.matrix ? transform(*i.placement.matrix) * outer : outer;
        const GfxColorTransform c = combined(i.placement.color, outer_color);
        if (c.multiply[3] <= 0 && c.add[3] <= 0) return;
        const auto mode = blend_mode(i.placement.blend);
        const auto before = p.compositionMode();
        if (mode != QPainter::CompositionMode_SourceOver) p.setCompositionMode(mode);
        if (const auto* s = std::get_if<GfxShape>(&i.character->what)) shape(*i.movie, *s, i.placement.ratio.value_or(0), m, c);
        else if (const auto* t = std::get_if<GfxStaticText>(&i.character->what)) static_text(*i.movie, *t, m, c);
        else if (const auto* e = std::get_if<GfxEditText>(&i.character->what)) edit_text(*i.movie, *e, m, c);
        else children(i, m, c);
        p.setCompositionMode(before);
    }

    void children(const Instance& i, const QTransform& m, const GfxColorTransform& c) {
        std::vector<int> clips;  // up to which depth each clip reaches
        for (const auto& [depth, child] : i.children) {
            while (!clips.empty() && depth > clips.back()) {
                p.restore();
                clips.pop_back();
            }
            if (child.placement.clip) {
                p.save();
                p.setTransform({});
                p.setClipPath(outline(child, m), Qt::IntersectClip);
                clips.push_back(*child.placement.clip);
            } else {
                draw(child, m, c);
            }
        }
        for (; !clips.empty(); clips.pop_back()) p.restore();
    }

private:
    // A clip's shape on the page
    QPainterPath outline(const Instance& i, const QTransform& outer) {
        QPainterPath out;
        if (!i.character) return out;
        const QTransform m = i.placement.matrix ? transform(*i.placement.matrix) * outer : outer;
        if (const auto* s = std::get_if<GfxShape>(&i.character->what)) {
            for (const GfxLayer& l : s->layers)
                if (l.fill >= 0) out.addPath(m.map(layer_path(*i.movie, *s, l, i.placement.ratio.value_or(0))));
        } else if (const auto* t = std::get_if<GfxEditText>(&i.character->what)) {
            const auto& b = t->bounds;
            QPainterPath box;
            box.addRect(QRectF(QPointF(b.x_min / 20.0, b.y_min / 20.0), QPointF(b.x_max / 20.0, b.y_max / 20.0)));
            out = m.map(box);
        } else {
            for (const auto& [depth, child] : i.children) out.addPath(outline(child, m));
        }
        return out;
    }

    static QPainterPath layer_path(Movie& movie, const GfxShape& s, const GfxLayer& l, double ratio) {
        return s.morph && ratio > 0 ? outline_path(l.outlines, &l.end, ratio) : movie.path(l);
    }

    void shape(Movie& movie, const GfxShape& s, double ratio, const QTransform& m, const GfxColorTransform& c) {
        p.setTransform(m);
        for (const GfxLayer& l : s.layers) {
            const QPainterPath path = layer_path(movie, s, l, ratio);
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
                p.strokePath(path, pen);
            }
        }
    }

    void fill(Movie& movie, const GfxFill& f, const QPainterPath& path, const GfxColorTransform& c) {
        if (f.kind == GfxFill::Kind::Solid) return p.fillPath(path, color(f.color, c));
        const QTransform own = transform(f.matrix);
        if (!own.isInvertible()) return;
        if (f.kind == GfxFill::Kind::Bitmap) {
            const auto picture = movie.picture(f.bitmap);
            const auto found = movie.character(f.bitmap);
            const auto* b = found.character ? std::get_if<GfxBitmap>(&found.character->what) : nullptr;
            if (!picture || picture->isNull() || !b) return p.fillPath(path, QColor(255, 0, 255, 70));  // a picture that is not there
            // The file is stretched to the size the movie gives.
            const QTransform stretch = QTransform::fromScale(b->width > 0 ? b->width / picture->width() : 1, b->height > 0 ? b->height / picture->height() : 1);
            const QImage image = tinted(*picture, c);
            p.setRenderHint(QPainter::SmoothPixmapTransform, f.smooth);
            if (f.repeat) {
                QBrush brush(image);
                brush.setTransform(stretch * own);
                p.fillPath(path, brush);
            } else {
                p.save();
                p.setClipPath(path, Qt::IntersectClip);
                p.setTransform(stretch * own, true);
                p.drawImage(QPointF(0, 0), image);
                p.restore();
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
        p.fillPath(path, brush);
    }

    void glyph(const GfxFont& font, int index, double x, double y, double size, const QTransform& m, const QColor& c) {
        p.setTransform(QTransform(size, 0, 0, size, x, y) * m);
        p.fillPath(library.glyph_path(font, index), c);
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
    void edit_text(Movie& movie, const GfxEditText& t, const QTransform& m, const GfxColorTransform& c) {
        const QRectF box(QPointF(t.bounds.x_min / 20.0, t.bounds.y_min / 20.0), QPointF(t.bounds.x_max / 20.0, t.bounds.y_max / 20.0));
        p.save();
        p.setTransform(m);
        if (t.flags & GfxEditText::Border) {
            p.setPen(QPen(color({0, 0, 0, 255}, c), 0));
            p.setBrush(color({255, 255, 255, 255}, c));
            p.drawRect(box);
        }
        const std::string source = library.document ? library.document->resolved(t.text.value_or(""), library.language) : t.text.value_or("");
        if (source.empty()) return p.restore();
        p.setClipRect(box, Qt::IntersectClip);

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
                double x = left + indent;
                if (par.align & Qt::AlignHCenter) x = (left + right - total) / 2;
                else if (par.align & Qt::AlignRight) x = right - total;
                for (const Letter& l : line) {
                    if (l.font && l.glyph >= 0) {
                        glyph(*l.font, l.glyph, x, y + ascent, l.size, m, l.color);
                    } else if (!l.c.isSpace()) {
                        p.setTransform(m);
                        QFont f("sans-serif");
                        f.setPixelSize(std::max(1, static_cast<int>(l.size)));
                        p.setFont(f);
                        p.setPen(l.color);
                        p.drawText(QPointF(x, y + ascent), QString(l.c));
                    }
                    x += l.advance;
                }
                y += ascent + descent + layout.leading / 20.0;
            }
        }
        p.restore();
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

    QPainter& p;
    Library& library;
};

} // namespace

// ---- the view -----------------------------------------------------------------

MovieView::MovieView(QWidget* parent) : QWidget(parent), library_(std::make_unique<Library>()) {
    setMinimumSize(320, 240);
    connect(&timer_, &QTimer::timeout, this, [this] {
        root_.advance();
        frame_ = root_.frame;
        emit frame_changed(static_cast<int>(frame_));
        update();
    });
}

void MovieView::show_document(const Document& document, const std::string& language, bool keep_frame) {
    const size_t frame = keep_frame ? frame_ : 0;
    root_ = {};
    library_ = std::make_unique<Library>();
    library_->language = language;
    movie_ = document.is_open() ? library_->open(document) : nullptr;
    if (!keep_frame) sprite_.reset();
    restart();
    set_frame(frame);
}

void MovieView::show_sprite(std::optional<uint16_t> id) {
    sprite_ = id;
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
    if (!movie_) return update();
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

void MovieView::draw(QPainter& p, QRectF room) {
    if (!movie_) return;
    const QRectF stage = rect_of(movie_->scene.stage);
    if (stage.isEmpty()) return;
    const double scale = std::min(room.width() / stage.width(), room.height() / stage.height());
    QTransform m;
    m.translate(room.center().x(), room.center().y());
    m.scale(scale, scale);
    if (!sprite_) m.translate(-stage.center().x(), -stage.center().y());  // a sprite's own middle is where it is placed
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (!sprite_) {
        const auto& b = movie_->scene.background;
        p.fillRect(m.mapRect(stage), QColor(b[0], b[1], b[2]));
        p.setClipRect(m.mapRect(stage));
    }
    Artist artist(p, *library_);
    if (sprite_) artist.draw(root_, m, {});
    else artist.children(root_, m, {});
}

void MovieView::paintEvent(QPaintEvent*) {
    // Drawn on an image: Qt's blend modes need one, and it looks the same everywhere.
    QPainter(this).drawImage(0, 0, render(size()));
}

QImage MovieView::render(QSize size) {
    QImage image(size.expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(96, 100, 106));
    QPainter p(&image);
    draw(p, QRectF(QPointF(0, 0), QSizeF(size)));
    return image;
}

} // namespace gfx_editor
