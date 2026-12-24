#include "sample_game.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

static void init_resources() { Q_INIT_RESOURCE(sample_game); }  // not inside a namespace

namespace gfx_editor {

using lu::assets::GfxPlayer;
using lu::assets::GfxValue;

static GfxValue value(GfxPlayer& p, const QJsonValue& v) {
    switch (v.type()) {
        case QJsonValue::Bool: return v.toBool();
        case QJsonValue::Double: return v.toDouble();
        case QJsonValue::String: return v.toString().toStdString();
        case QJsonValue::Array: {
            std::vector<GfxValue> all;
            for (const QJsonValue& x : v.toArray()) all.push_back(value(p, x));
            return p.list(std::move(all));
        }
        case QJsonValue::Object: {
            std::vector<std::pair<std::string, GfxValue>> all;
            const QJsonObject o = v.toObject();
            for (auto it = o.begin(); it != o.end(); ++it) all.emplace_back(it.key().toStdString(), value(p, it.value()));
            return p.object(all);
        }
        default: return GfxValue::null();
    }
}

SampleGame::SampleGame() {
    init_resources();
    QFile f(":/sample_game.json");
    if (f.open(QIODevice::ReadOnly)) data_ = QJsonDocument::fromJson(f.readAll()).object();
}

std::vector<std::pair<std::string, GfxValue>> SampleGame::messages(GfxPlayer& player) const {
    std::vector<std::pair<std::string, GfxValue>> out;
    for (const QJsonValue& m : data_["messages"].toArray()) out.emplace_back(m[0].toString().toStdString(), value(player, m[1]));
    return out;
}

QJsonObject SampleGame::item(int template_id, const Phrase& phrase) const {
    const QJsonArray all = data_["inventory"].toObject()["items"].toArray();
    for (qsizetype i = 0; i < all.size(); ++i) {
        QJsonObject o = all[i].toObject();
        if (o["templateID"].toInt() != template_id) continue;
        const auto name = phrase(QString("Objects_%1_name").arg(template_id).toStdString());
        o["name"] = QString::fromStdString(name.value_or("Item " + std::to_string(template_id)));
        o["id"] = QString::number(1000 + i);
        o["location"] = i;
        for (const auto& [key, none] : {std::pair<const char*, QJsonValue>{"count", 1}, {"stackSize", 1}, {"isEquipped", false}, {"isBound", false}, {"skillCooldownID", 0}, {"skillCurrentCooldown", 0},
                                        {"skillTotalCooldown", 0}, {"skills", QJsonArray()}, {"level", 0}, {"enabled", true}, {"moderated", 2}, {"subkey", "0"}, {"locked", false}, {"deletable", true}})
            if (!o.contains(key)) o[key] = none;
        return o;
    }
    return {};
}

GfxValue SampleGame::answer(GfxPlayer& player, const std::string& name, const std::vector<GfxValue>& arguments, const Phrase& phrase) {
    const bool character = name == "callGameObjectService";
    if ((!character && name != "callService") || arguments.size() < (character ? 2u : 1u)) return {};
    const std::string& service = arguments[character ? 1 : 0].text;
    const GfxValue asked = arguments.size() > (character ? 2u : 1u) ? arguments[character ? 2 : 1] : GfxValue();
    if (service == "GetLocalizedString" || service == "GetLocalizedStringWithParams") {
        const std::string id = player.member(asked, "string").text;
        std::string text = phrase(id).value_or(id);
        // "%(name)" in the text stands for a parameter
        const GfxValue given = player.member(asked, "params");
        for (const std::string& key : player.members(given)) {
            const std::string mark = "%(" + key + ")", with = player.text_of(player.member(given, key));
            for (size_t i = 0; (i = text.find(mark, i)) != std::string::npos; i += with.size()) text.replace(i, mark.size(), with);
        }
        return player.object({{"string", text}});
    }
    if (service == "GetGameState") return player.object({{"state", state}, {"context", player.object({})}});
    const QJsonValue found = data_[character ? "character" : "services"][QString::fromStdString(service)];
    if (found.isUndefined()) return {};
    const int asked_item = static_cast<int>(player.member(asked, "templateID").number);
    if (found.toString() == "$item") {
        const QJsonObject o = item(asked_item, phrase);
        return o.isEmpty() ? GfxValue() : value(player, o);
    }
    if (found.toString() == "$items") {
        // The backpack's first tab has the items, the others are empty
        std::vector<GfxValue> items;
        const QJsonArray all = data_["inventory"].toObject()["items"].toArray();
        const int from = static_cast<int>(player.member(asked, "offset").number), count = static_cast<int>(player.member(asked, "count").number);
        if (player.member(asked, "invType").number == 0)
            for (int i = from; i < all.size() && i < from + count; ++i) items.push_back(value(player, item(all[i].toObject()["templateID"].toInt(), phrase)));
        return player.object({{"size", data_["inventory"].toObject()["size"].toInt()}, {"items", player.list(std::move(items))}});
    }
    return value(player, found);
}

} // namespace gfx_editor
