#pragma once
// sample_game.h — answers what a movie asks the game, from sample_game.json: a player with some
// health, coins and a backpack. So the game's windows are not empty in the editor.

#include "scaleform/gfx/gfx_player.h"

#include <QJsonObject>
#include <functional>
#include <optional>

namespace gfx_editor {

class SampleGame {
public:
    SampleGame();
    // phrase: a text of locale.xml by its ID
    using Phrase = std::function<std::optional<std::string>(const std::string& id)>;
    // name: "callService", "callGameObjectService" and so on, as the movies ask. Undefined: no answer
    lu::assets::GfxValue answer(lu::assets::GfxPlayer& player, const std::string& name, const std::vector<lu::assets::GfxValue>& arguments, const Phrase& phrase);
    std::string state = "gameplay";  // which windows are there: see hud.xml

private:
    QJsonObject item(int template_id, const Phrase& phrase) const;
    QJsonObject data_;
};

} // namespace gfx_editor
