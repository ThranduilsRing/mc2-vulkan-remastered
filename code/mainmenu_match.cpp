// MainMenu: the lobby proof rows, the stopped-match sentence, the result page and the host-left dialog.
// Declared in mainmenu.h and match_stop.h; shared names in mainmenu_internal.h.
/*************************************************************************************************\
MainMenu.cpp			: Implementation of the MainMenu component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "mainmenu_internal.h"

// 219 proof row (mouse-script runs only): the loaded campaign at the lobby and back at the menu after a match must be equal.
void campaignProofRow(std::string_view stage) {
    if (mc2::gate::str<"MC2_INPUT_SCRIPT">().empty() || !mc2_diag::tagRequested("COOP_UI") || !LogisticsData::instance || !LogisticsData::instance->hasCampaignRules()) return;
    auto& data = *LogisticsData::instance;
    const bool ready = data.mechBayDataReady();   // read first: the accessors below build the tables
    std::string inventory, tables;
    for (const auto* mech : data.getInventory())
        inventory += std::to_string(mech->getID()) + ":" + std::to_string(mech->getCost()) + ",";
    int count = 0;
    data.getEncyclopediaMechs(nullptr, count);
    std::vector<const LogisticsVariant*> variants(count);
    data.getEncyclopediaMechs(variants.data(), count);
    for (const auto* variant : variants)
        tables += std::to_string(variant->getID()) + ":" + std::to_string(variant->getCost()) + ",";
    count = 0;
    data.getAllComponents(nullptr, count);
    std::vector<LogisticsComponent*> components(count);
    data.getAllComponents(components.data(), count);
    for (const auto* component : components)
        tables += std::to_string(component->getID()) + ":" + std::to_string(component->getCost()) + ",";
    std::fprintf(stderr, "[MP_CAMPAIGN] stage=%.*s ready=%d cbills=%d rp=%d force=%zu inventory=%s tables=%s last=%s\n", static_cast<int>(stage.size()), stage.data(), ready ? 1 : 0,
        data.getCBills(), data.getResourcePoints(), data.getForceGroup().size(), inventory.c_str(), tables.c_str(),
        data.getLastMission().c_str());
}
// Report real hit regions to the tailed mouse script; never activate controls here.
void coopProofWidget(std::string_view name, float left, float top, float right, float bottom, float width, float height) {
    if (mc2::gate::str<"MC2_INPUT_SCRIPT">().empty()) return;
    // Report a region only once it has held still for a few frames, and again if it later moves: the first frame of a
    // window lays out differently from the settled one, and a small window (a 640x360 pair) puts that stale position
    // outside the real button.
    auto& seen = coopWidgets;
    char position[48];
    std::snprintf(position, sizeof(position), "%.3f %.3f", (left + right) * 400 / width, (top + bottom) * 300 / height);
    auto& item = seen[std::string(name)];
    item.stable = item.position == position ? item.stable + 1 : 0;
    item.position = position;
    if (item.stable >= 5 && item.printed != position && mc2_diag::tagRequested("COOP_UI")) {
        item.printed = position;
        std::fprintf(stderr, "[COOP_UI] %.*s %s\n", static_cast<int>(name.size()), name.data(), position);
    }
}
// The sentence for the one-button dialog that explains why the match stopped ("" when this player chose Leave: nothing to explain).
// One row per return to the menu, judged by scripts/run_mp_loopback_proof.py; the path is last because it may hold spaces.
std::string takeStoppedMatchText() {
    auto stop = std::move(*stoppedMatch);
    stoppedMatch.reset();
    const auto now = campaignUnits();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stop.notice.at).count();
    std::fprintf(stderr, "[MP_STOP v1] at_menu reason=%s ms=%lld flag=%d inventory=%d/%d force=%d/%d log=%s\n",
        mc2::net::stopReasonId(stop.notice.reason), static_cast<long long>(ms), justStartMission ? 1 : 0,
        stop.before.inventory, now.inventory, stop.before.forceGroup, now.forceGroup, stop.notice.log.c_str());
    std::fflush(stderr);
    return mc2::net::stopSentence(stop.notice);
}
// 219: one box for every outcome of a lobby match (Logistics::render after the result); Continue goes to the main menu. 1134: it is the
// game's own one-button dialog (the art, font and button of the stop notice); the numbers are read from the page, never counted here.
void mc2::net::drawResultPage() {
    auto& page = resultPage;
    static bool began = false;
    auto* dialog = LogisticsOneButtonDialog::instance();
    if (!dialog) {
        page.continued = true;   // no dialog art loaded: nothing to show, the menu comes back
        return;
    }
    userInput->mouseOn();
    if (!began) {
        const auto row = [](std::string_view who, const SideTally& side) {
            return std::format("{}: {} {}, {} lost, {} destroyed", who, side.started, side.started == 1 ? "unit" : "units", side.lost, side.destroyed);
        };
        const char* result = page.outcome == Outcome::Won ? "Mission won" : page.outcome == Outcome::Lost ? "Mission lost" : "Draw";
        const std::string text = std::format("{}: {}, {}\n{}\n{}\n{}", page.mission, result, matchClock(page.stats.ticks),
            row(mc2::net::matchPlayerName(true), page.stats.side[0]), row(mc2::net::matchPlayerName(false), page.stats.side[1]), row("Enemy", page.stats.side[2]));
        dialog->setText(IDS_DIALOG_OK, IDS_DIALOG_OK, IDS_DIALOG_OK);
        dialog->setText(text.c_str());
        dialog->begin();
        began = true;
    }
    dialog->update();
    dialog->render();
    const auto* ok = dialog->getButton(0);
    float x = ok ? ok->globalLeft() : 0, y = ok ? ok->globalTop() : 0, w = ok ? ok->width() : 0, h = ok ? ok->height() : 0;
    float width = Environment.screenWidth, height = Environment.screenHeight;
    if (dialog->getDefsElementScreenRect("game.mcl_dialog_onebutton.button.cancel_okay_whatever_button", x, y, w, h)) GuiRuntime::GetDisplaySize(width, height);
    if (w > 0 && h > 0) coopProofWidget("Continue", x, y, x + w, y + h, width, height);
    if (!page.announced) {
        page.announced = true;
        if (mc2_diag::tagRequested("COOP_UI")) {
            std::fprintf(stderr, "[MP_RESULT] tick=%llu outcome=%s\n", static_cast<unsigned long long>(page.tick), outcomeText(page.outcome));
            const auto& s = page.stats;
            std::fprintf(stderr, "[MP_STATS] tick=%llu host=%d/%d/%d client=%d/%d/%d enemy=%d/%d/%d\n", static_cast<unsigned long long>(s.ticks),
                s.side[0].started, s.side[0].lost, s.side[0].destroyed, s.side[1].started, s.side[1].lost, s.side[1].destroyed,
                s.side[2].started, s.side[2].lost, s.side[2].destroyed);
        }
    }
    if (dialog->isDone()) {
        began = false;
        page.continued = true;
        coopWidgets.clear();
    }
}
void coopProofItem(std::string_view name) {
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const auto size = ImGui::GetIO().DisplaySize;
    coopProofWidget(name, a.x, a.y, b.x, b.y, size.x, size.y);
}
void coopProofRegion(std::string_view name, float x, float y, float w, float h, float width, float height) {
    coopProofWidget(name, x, y, x + w, y + h, width, height);
}
CampaignUnits campaignUnits() {
    if (!LogisticsData::instance) return {};
    return {static_cast<int>(LogisticsData::instance->getInventory().size()), static_cast<int>(LogisticsData::instance->getForceGroup().size())};
}
void showMatchStopped(mc2::net::StopNotice notice, CampaignUnits before) {
    stoppedMatch = StoppedMatch{std::move(notice), before};
    coopWidgets.clear();   // the scripted player waits for rows printed after the stop
}

void MainMenu::setHostLeftDlg( mc2::czstring playerName )
{
	LogisticsOneButtonDialog::instance()->setPlayerLeftText( playerName );

	if ( MPlayer && MPlayer->playerInfo[MPlayer->commanderID].booted )
	{
		LogisticsOneButtonDialog::instance()->setText( IDS_MP_PLAYER_KICKED,
					IDS_DIALOG_OK, IDS_DIALOG_OK );

	}
	LogisticsOneButtonDialog::instance()->begin();
	bHostLeftDlg = true;

}
