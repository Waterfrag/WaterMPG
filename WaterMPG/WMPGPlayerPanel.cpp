#include "WMPGPlayerPanel.h"

#include "WMPGAppState.h"

#include <imgui.h>

#include <string>

namespace
	{
	void DrawSeasonRow(const char* label, const WMPGPlayerSeasonStats* season)
		{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(label);

		if (season == nullptr || !season->HasData())
			{
			ImGui::TableSetColumnIndex(1);
			ImGui::TextDisabled("aucune donnee");
			return;
			}

		ImGui::TableSetColumnIndex(1); ImGui::Text("%d", season->clubMatches);
		ImGui::TableSetColumnIndex(2); ImGui::Text("%d", season->matchesPlayed);
		ImGui::TableSetColumnIndex(3); ImGui::Text("%d", season->matchesStarted);
		ImGui::TableSetColumnIndex(4); ImGui::Text("%d", season->goals);
		ImGui::TableSetColumnIndex(5); ImGui::Text("%d", season->assists);
		ImGui::TableSetColumnIndex(6);
		if (season->averageRating) ImGui::Text("%.2f", *season->averageRating);
		else ImGui::TextDisabled("-");
		}
	}

WMPGPlayerPanel::WMPGPlayerPanel(WMPGAppState& state)
	: Water::WUIPanel("PlayerPanel", "Joueur", false),
	m_state(state)
	{
	}

void WMPGPlayerPanel::DrawContent()
	{
	const WMPGMercatoEngine& engine = m_state.engine;

	if (!engine.HasResults() || !m_state.selectedPlayer || *m_state.selectedPlayer >= engine.GetDataSet().players.size())
		{
		ImGui::TextDisabled("Selectionnez un joueur dans le tableau du mercato.");
		return;
		}

	const std::size_t index = *m_state.selectedPlayer;
	const WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	const WMPGPlayerProfile& player = dataSet.players[index];
	const WMPGPlayerEvaluation& evaluation = engine.GetEvaluations()[index];
	const WMPGBidRange& bid = engine.GetBids()[index];

	// --- En-tete --------------------------------------------------------------
	ImGui::Text("%s %s", player.firstName.c_str(), player.lastName.c_str());
	ImGui::TextDisabled("%s - %s (%s) - cote %d", dataSet.GetClubName(player.clubId).c_str(),
		WMPGPositionName(player.position), WMPGUltraPositionShortName(player.ultraPosition), player.quotation);

	if (const char* status = WMPGAvailabilityName(player.availability); *status != '\0')
		ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Statut MPG : %s", status);

	if (engine.IsOwned(index)) ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Deja dans l'effectif");
	else if (!engine.GetAvailability()[index]) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Achete par un autre coach");
	else if (engine.IsInPlan(index)) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Dans l'effectif optimal");

	for (const std::string& note : evaluation.notes)
		ImGui::BulletText("%s", note.c_str());

	ImGui::Separator();

	// --- Synthese ---------------------------------------------------------------
	ImGui::Text("Note : %.1f / 100", evaluation.score);
	ImGui::ProgressBar(static_cast<float>(evaluation.score / 100.0), ImVec2(-FLT_MIN, 0.0f), "");

	ImGui::Text("Titularisation %.0f%%   Buts attendus %.1f   Note MPG %.2f   Calendrier %.2f   Fiabilite %.0f%%",
		evaluation.startProbability * 100.0, evaluation.expectedGoals, evaluation.expectedRating, evaluation.calendarFactor, evaluation.reliability * 100.0);

	if (evaluation.injuredMatches + evaluation.suspendedMatches > 0)
		ImGui::TextDisabled("Titularisation calculee hors matchs manques sur blessure (%d) et suspension (%d).", evaluation.injuredMatches, evaluation.suspendedMatches);

	ImGui::Spacing();
	ImGui::Text("Mise : min %d   cible %d   max %d", bid.minimum, bid.target, bid.maximum);
	ImGui::TextDisabled("Valeur estimee %.0f   prix de marche estime %.0f   %s", bid.fairValue, bid.marketEstimate, bid.comment.c_str());

	// --- Decomposition de la note -------------------------------------------------
	if (ImGui::CollapsingHeader("Decomposition de la note", ImGuiTreeNodeFlags_DefaultOpen))
		{
		if (evaluation.positionNeutral)
			{
			// Note en points de match attendus : chaque ligne est deja une contribution.
			for (const WMPGCriterionScore& criterion : evaluation.breakdown)
				{
				if (criterion.criterionId == "play") ImGui::BulletText("%s", criterion.label.c_str());
				else ImGui::BulletText("%s : %+.1f", criterion.label.c_str(), criterion.weight);
				}
			ImGui::TextDisabled("Note = points de match que le joueur fait gagner par journee, meme unite pour tous les postes.");
			}
		else
		{
		double weightTotal = 0.0;
		for (const WMPGCriterionScore& criterion : evaluation.breakdown) weightTotal += criterion.weight;

		if (ImGui::BeginTable("##Breakdown", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp))
			{
			ImGui::TableSetupColumn("Critere", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn("Valeur", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("Niveau (poste)", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableSetupColumn("Poids", ImGuiTableColumnFlags_WidthStretch, 0.8f);
			ImGui::TableSetupColumn("Points", ImGuiTableColumnFlags_WidthStretch, 0.8f);
			ImGui::TableHeadersRow();

			for (const WMPGCriterionScore& criterion : evaluation.breakdown)
				{
				if (criterion.weight <= 0.0) continue;

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(criterion.label.c_str());
				ImGui::TableSetColumnIndex(1);
				if (criterion.hasValue) ImGui::Text("%.3g", criterion.rawValue);
				else ImGui::TextDisabled("n/d");
				ImGui::TableSetColumnIndex(2); ImGui::ProgressBar(static_cast<float>(criterion.normalized), ImVec2(-FLT_MIN, 0.0f));
				ImGui::TableSetColumnIndex(3); ImGui::Text("%.1f", criterion.weight);
				ImGui::TableSetColumnIndex(4); ImGui::Text("%.1f", weightTotal > 0.0 ? 100.0 * criterion.weight * criterion.normalized / weightTotal : 0.0);
				}

			ImGui::EndTable();
			}

		ImGui::TextDisabled("Points = contribution a la note avant penalite d'incertitude.");
		}
		}

	// --- Statistiques -------------------------------------------------------------
	if (ImGui::CollapsingHeader("Statistiques", ImGuiTreeNodeFlags_DefaultOpen))
		{
		if (ImGui::BeginTable("##Seasons", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders))
			{
			ImGui::TableSetupColumn("Saison");
			ImGui::TableSetupColumn("Matchs club");
			ImGui::TableSetupColumn("Joues");
			ImGui::TableSetupColumn("Titulaire");
			ImGui::TableSetupColumn("Buts");
			ImGui::TableSetupColumn("Passes");
			ImGui::TableSetupColumn("Note moy.");
			ImGui::TableHeadersRow();

			DrawSeasonRow("En cours", &player.currentSeason);
			DrawSeasonRow("Precedente", player.previousSeason ? &*player.previousSeason : nullptr);

			ImGui::EndTable();
			}

		if (!player.currentSeason.matches.empty())
			{
			ImGui::TextUnformatted("Derniers matchs :");

			for (auto iterator = player.currentSeason.matches.rbegin(); iterator != player.currentSeason.matches.rend(); ++iterator)
				{
				const WMPGPlayerMatchStats& match = *iterator;
				std::string rating = match.rating ? std::to_string(*match.rating).substr(0, 3) : "-";

				ImGui::BulletText("J%d %s %s : %s, note %s%s", match.gameweek, match.home ? "vs" : "@",
					dataSet.GetClubName(match.opponentClubId).c_str(),
					match.started ? "titulaire" : match.played ? "remplacant" : "absent",
					rating.c_str(), match.goals > 0 ? (", " + std::to_string(match.goals) + " but(s)").c_str() : "");
				}
			}
		}

	// --- Calendrier sur la periode -----------------------------------------------
	if (ImGui::CollapsingHeader("Calendrier de la periode"))
		{
		const WMPGLeagueContext& league = dataSet.league;
		int known = 0;

		for (const WMPGFixture& fixture : dataSet.fixtures)
			{
			if (fixture.gameweek < league.firstGameweek || fixture.gameweek > league.lastGameweek) continue;

			const bool home = fixture.homeClubId == player.clubId;
			if (!home && fixture.awayClubId != player.clubId) continue;

			known++;
			ImGui::BulletText("J%d %s %s", fixture.gameweek, home ? "vs" : "@", dataSet.GetClubName(home ? fixture.awayClubId : fixture.homeClubId).c_str());
			}

		if (known < league.GameweekCount())
			ImGui::TextDisabled("%d journee(s) sur %d sans adversaire connu (comptees comme neutres).", league.GameweekCount() - known, league.GameweekCount());
		}
	}
