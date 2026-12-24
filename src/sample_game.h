#pragma once
// sample_game.h — answers what a movie asks the game, from sample_game.json: a player with some
// health, coins and a backpack. So the game's windows are not empty in the editor.

#include "movie_view.h"

#include <QJsonObject>

namespace gfx_editor {

class SampleGame : public Game {
public:
    SampleGame();
    lu::assets::GfxValue answer(lu::assets::GfxPlayer& player, const std::string& name, const std::vector<lu::assets::GfxValue>& arguments, const Phrase& phrase) override;
    std::vector<std::pair<std::string, lu::assets::GfxValue>> messages(lu::assets::GfxPlayer& player) const override;

private:
    QJsonObject item(int template_id, const Phrase& phrase) const;
    QJsonObject data_;
};

} // namespace gfx_editor
