#include "WMPGPlayerPanel.h"

#include <cctype>

#include "WMPGAppState.h"
#include "WMPGCorrections.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <vector>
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
	// Correction saisie a l'image precedente : reappliquee avant tout affichage (le recalcul
	// remplace les evaluations).
	if (m_correctionsEdited)
		{
		m_correctionsEdited = false;
		m_state.OnCorrectionsEdited();
		}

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

	// Saison complete a la demande : le pool ne donne que les derniers matchs (applique a une image suivante).
	if (!player.currentSeason.matchesComplete && player.currentSeason.HasData())
		m_state.RequestPlayerDetails(player.id);

	// --- En-tete --------------------------------------------------------------
	ImGui::Text("%s %s", player.firstName.c_str(), player.lastName.c_str());
	ImGui::TextDisabled("%s - %s (%s) - cote %d", dataSet.GetClubName(player.clubId).c_str(),
		WMPGPositionName(player.position), WMPGUltraPositionShortName(player.ultraPosition), player.quotation);

	const bool availabilityCorrected = player.SourceAvailability() != player.availability;
	const auto& event = player.lastMatchEvent;
	const bool betinfApplied = player.externalStatus && player.externalStatus->applied;
	const bool fromLastMatch = event && event->applied && (event->IsSuspension() || !betinfApplied);
	const bool fromBetinf = betinfApplied && !fromLastMatch;
	if (const char* status = WMPGAvailabilityName(player.availability); *status != '\0')
		ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), availabilityCorrected ? "Statut corrige : %s"
			: (fromLastMatch ? "Statut (dernier match) : %s" : fromBetinf ? "Statut Betinf : %s" : "Statut MPG : %s"), status);
	else if (availabilityCorrected)
		ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Statut corrige : Disponible");

	// Dernier match de son club (detail MPG du match) : sortie sur blessure, expulsion, jaune qui suspend.
	if (event)
		{
		const std::string text = event->Describe();
		ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "%c%s%s", static_cast<char>(std::toupper(static_cast<unsigned char>(text[0]))), text.c_str() + 1,
			event->applied ? (event->IsSuspension() ? " : suspendu au prochain match" : "") : " - statut MPG / Betinf prime");
		}

	// Entree Betinf : affichee meme quand MPG prime (statut deja connu) ou qu'elle est perimee (le joueur a rejoue).
	if (const auto& external = player.externalStatus)
		{
		const std::string detail = (external->reason.empty() ? std::string("sans motif") : external->reason)
			+ (external->marker.empty() ? "" : ", " + external->marker) + ", maj " + external->date;
		const char* note = external->outdated ? " - a rejoue depuis, ignore" : (external->applied ? "" : " - MPG prime");
		ImGui::TextColored(external->outdated ? ImVec4(0.6f, 0.6f, 0.6f, 1.0f) : ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "%s : %s (%s)%s",
			external->source.c_str(), *WMPGAvailabilityName(external->availability) ? WMPGAvailabilityName(external->availability) : "Disponible", detail.c_str(), note);
		if (ImGui::IsItemHovered() && !external->sourceUpdated.empty())
			ImGui::SetTooltip("Page %s mise a jour le %s. Marqueurs : ?+ probable, ? incertain, ?- peu probable, - forfait, s suspendu ; sans marqueur : blesse (absent sans motif).",
				external->source.c_str(), external->sourceUpdated.c_str());
		}
	if (player.mpgPosition && *player.mpgPosition != player.position)
		ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Poste corrige : %s (MPG : %s)", WMPGPositionName(player.position), WMPGPositionName(*player.mpgPosition));

	if (engine.IsOwned(index)) ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Deja dans l'effectif");
	else if (!engine.GetAvailability()[index]) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Achete par un autre coach");
	else if (engine.IsInPlan(index)) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Dans l'effectif optimal");

	for (const std::string& note : evaluation.notes)
		ImGui::BulletText("%s", note.c_str());

	DrawCorrections(player);

	ImGui::Separator();

	// --- Synthese ---------------------------------------------------------------
	ImGui::Text("Note : %.1f / 100", evaluation.score);
	ImGui::ProgressBar(static_cast<float>(evaluation.score / 100.0), ImVec2(-FLT_MIN, 0.0f), "");

	ImGui::Text("Titularisation %.0f%%   Buts attendus %.1f   Note MPG %.2f   Calendrier %.2f   Fiabilite %.0f%%",
		evaluation.startProbability * 100.0, evaluation.expectedGoals, evaluation.expectedRating, evaluation.calendarFactor, evaluation.reliability * 100.0);

	if (evaluation.injuredMatches + evaluation.suspendedMatches > 0)
		ImGui::TextDisabled("Titularisation calculee hors matchs manques sur blessure (%d) et suspension (%d).", evaluation.injuredMatches, evaluation.suspendedMatches);
	if (evaluation.previousUnavailableMatches > 0)
		ImGui::TextDisabled("Saison precedente (dans la fenetre) : %d match(s) manque(s) sur blessure ou suspension retire(s) du calcul.", evaluation.previousUnavailableMatches);

	// Historique des statuts publies par MPG avant chaque journee (saison en cours et precedente).
	const auto drawStatusHistory = [](const char* label, const WMPGPlayerSeasonStats& season)
		{
		if (season.statusHistoryGameweeks == 0) return;
		int counts[7] = {};
		for (const auto& [gameweek, status] : season.statusHistory)
			if (status >= 0 && status < 7) counts[status]++;
		if (season.statusHistory.empty())
			{
			ImGui::TextDisabled("Statuts MPG %s : jamais liste (%d journees)", label, season.statusHistoryGameweeks);
			return;
			}
		ImGui::TextDisabled("Statuts MPG %s : %d blesse, %d suspendu, %d incertain, %d absent (sur %d journees)", label,
			counts[2], counts[3], counts[1], counts[6], season.statusHistoryGameweeks);
		if (ImGui::IsItemHovered())
			{
			std::string detail;
			for (const auto& [gameweek, status] : season.statusHistory)
				{
				const char* code = status == 1 ? "I" : status == 2 ? "B" : status == 3 ? "S" : status == 6 ? "A" : status == 4 || status == 5 ? "R" : "?";
				detail += (detail.empty() ? "" : "  ") + std::string("J") + std::to_string(gameweek) + ":" + code;
				}
			ImGui::SetTooltip("Liste publiee par MPG avant chaque journee (B blesse, S suspendu, I incertain, A absent, R match reporte / avance) :\n%s", detail.c_str());
			}
		};
	drawStatusHistory("cette saison", player.currentSeason);
	if (player.previousSeason) drawStatusHistory("saison precedente", *player.previousSeason);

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
			// Note ponderee par criteres (0-100) : niveau normalise par poste x poids.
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

		if (!player.currentSeason.matchesComplete && player.currentSeason.HasData())
			{
			if (m_state.IsLoadingPlayerDetails(player.id))
				ImGui::TextDisabled("Chargement de la saison complete...");
			else if (const std::string* error = m_state.GetPlayerDetailsError(player.id))
				ImGui::TextDisabled("Saison complete indisponible (%s).", error->c_str());
			}

		if (!player.currentSeason.matches.empty())
			{
			ImGui::TextUnformatted(player.currentSeason.matchesComplete ? "Matchs de la saison :" : "Derniers matchs :");

			for (auto iterator = player.currentSeason.matches.rbegin(); iterator != player.currentSeason.matches.rend(); ++iterator)
				{
				const WMPGPlayerMatchStats& match = *iterator;
				char rating[16] = "-";
				if (match.rating) std::snprintf(rating, sizeof(rating), "%.1f", *match.rating);

				ImGui::BulletText("J%d %s %s : %s, note %s%s", match.gameweek, match.home ? "vs" : "@",
					dataSet.GetClubName(match.opponentClubId).c_str(),
					match.started ? "titulaire" : match.played ? "remplacant" : "absent",
					rating, match.goals > 0 ? (", " + std::to_string(match.goals) + " but(s)").c_str() : "");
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

void WMPGPlayerPanel::DrawCorrections(const WMPGPlayerProfile& player)
	{
	WMPGCorrectionSet& corrections = m_state.corrections;
	const WMPGMercatoDataSet& dataSet = m_state.engine.GetDataSet();
	const int gameweek = WMPGCorrectionGameweek(dataSet);

	std::vector<std::size_t> own;
	for (std::size_t i = 0; i < corrections.GetCorrections().size(); ++i)
		if (corrections.GetCorrections()[i].playerId == player.id) own.push_back(i);

	char header[96];
	std::snprintf(header, sizeof(header), "Corrections manuelles (%d)###Corrections", static_cast<int>(own.size()));
	if (!ImGui::CollapsingHeader(header, own.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen))
		return;

	ImGui::TextDisabled("Championnat %d, journee de reference J%d. Les corrections sont gardees a part et reappliquees a chaque chargement.",
		corrections.GetChampionshipId(), gameweek);

	const int mpgAvailability = static_cast<int>(player.mpgAvailability.value_or(player.availability));
	const int mpgPosition = static_cast<int>(player.mpgPosition.value_or(player.position));
	ImGui::Text("MPG : %s, %s", WMPGCorrectionValueName(WMPGCorrectionKind::Availability, mpgAvailability).c_str(),
		WMPGPositionName(static_cast<WMPGPlayerPosition>(mpgPosition)));

	// --- Corrections du joueur ----------------------------------------------------
	if (!own.empty() && ImGui::BeginTable("##Corrections", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit))
		{
		ImGui::TableSetupColumn("Info");
		ImGui::TableSetupColumn("Valeur");
		ImGui::TableSetupColumn("Journees");
		ImGui::TableSetupColumn("Forcee");
		ImGui::TableSetupColumn("Etat", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("");
		ImGui::TableHeadersRow();

		std::optional<std::size_t> removed;
		for (const std::size_t index : own)
			{
			const WMPGCorrection& correction = corrections.GetCorrections()[index];
			const int source = correction.kind == WMPGCorrectionKind::Availability ? mpgAvailability : mpgPosition;

			ImGui::PushID(static_cast<int>(index));
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(WMPGCorrectionKindName(correction.kind));
			ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(WMPGCorrectionValueName(correction.kind, correction.value).c_str());
			ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(correction.RangeText().c_str());
			ImGui::TableSetColumnIndex(3);
			bool forced = correction.forced;
			if (ImGui::Checkbox("##forced", &forced))
				{
				corrections.SetForced(index, forced);
				m_correctionsEdited = true;
				}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Forcee : toujours appliquee.\nNon forcee : ignoree si MPG change d'avis depuis la saisie (MPG avait \"%s\").",
					correction.sourceValue >= 0 ? WMPGCorrectionValueName(correction.kind, correction.sourceValue).c_str() : "inconnu");

			ImGui::TableSetColumnIndex(4);
			const WMPGCorrectionState state = WMPGCorrectionSet::StateOf(correction, gameweek, source);
			const WMPGCorrection* winner = corrections.Find(player.id, correction.kind, gameweek, source);
			if (state == WMPGCorrectionState::Contradicted)
				ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "Ignoree : MPG dit %s", WMPGCorrectionValueName(correction.kind, source).c_str());
			else if (state == WMPGCorrectionState::Outside)
				ImGui::TextDisabled("Hors J%d", gameweek);
			else if (winner != &correction)
				ImGui::TextDisabled("Remplacee par une plus recente");
			else
				ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Appliquee");
			if (!correction.createdAt.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("Saisie le %s", correction.createdAt.c_str());

			ImGui::TableSetColumnIndex(5);
			if (ImGui::SmallButton("Supprimer")) removed = index;
			ImGui::PopID();
			}

		ImGui::EndTable();

		if (removed)
			{
			corrections.Remove(*removed);
			m_correctionsEdited = true;
			}
		}

	// --- Nouvelle correction ------------------------------------------------------
	if (m_formPlayerId != player.id)
		{
		m_formPlayerId = player.id;
		m_formKind = 0;
		m_formValue = static_cast<int>(WMPGPlayerAvailability::Injured);
		m_formFrom = gameweek;
		m_formTo = 0;
		m_formForced = false;
		}

	ImGui::Spacing();
	ImGui::TextUnformatted("Nouvelle correction");

	static const char* KINDS[] = { "Statut", "Poste" };
	ImGui::SetNextItemWidth(90.0f);
	if (ImGui::Combo("##kind", &m_formKind, KINDS, 2))
		m_formValue = m_formKind == 0 ? static_cast<int>(WMPGPlayerAvailability::Injured) : mpgPosition;

	const WMPGCorrectionKind kind = m_formKind == 0 ? WMPGCorrectionKind::Availability : WMPGCorrectionKind::Position;
	const int valueCount = kind == WMPGCorrectionKind::Availability ? static_cast<int>(WMPGPlayerAvailability::Unknown) : static_cast<int>(WMPG_POSITION_COUNT);
	m_formValue = std::clamp(m_formValue, 0, valueCount - 1);

	ImGui::SameLine();
	ImGui::SetNextItemWidth(130.0f);
	if (ImGui::BeginCombo("##value", WMPGCorrectionValueName(kind, m_formValue).c_str()))
		{
		for (int value = 0; value < valueCount; ++value)
			if (ImGui::Selectable(WMPGCorrectionValueName(kind, value).c_str(), value == m_formValue))
				m_formValue = value;
		ImGui::EndCombo();
		}

	ImGui::SameLine();
	ImGui::SetNextItemWidth(80.0f);
	ImGui::InputInt("de J", &m_formFrom);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80.0f);
	ImGui::InputInt("a J", &m_formTo);
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 : jusqu'a nouvel ordre.");
	m_formFrom = (std::max)(1, m_formFrom);
	m_formTo = m_formTo <= 0 ? 0 : (std::max)(m_formFrom, m_formTo);

	ImGui::SameLine();
	ImGui::Checkbox("Forcee", &m_formForced);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Non forcee : ignoree des que MPG change d'avis sur ce joueur (tu es prevenu).\nForcee : toujours appliquee.");

	ImGui::SameLine();
	if (ImGui::Button("Ajouter"))
		{
		WMPGCorrection correction;
		correction.playerId = player.id;
		correction.playerName = player.GetDisplayName();
		correction.kind = kind;
		correction.value = m_formValue;
		correction.fromGameweek = m_formFrom;
		correction.toGameweek = m_formTo;
		correction.forced = m_formForced;
		// Valeur MPG connue seulement pour la journee de reference.
		const WMPGCorrection range { .fromGameweek = m_formFrom, .toGameweek = m_formTo };
		if (range.Covers(gameweek))
			correction.sourceValue = kind == WMPGCorrectionKind::Availability ? mpgAvailability : mpgPosition;
		corrections.Add(std::move(correction));
		m_correctionsEdited = true;
		}

	ImGui::TextDisabled("Journees du championnat reel (Ligue Super : journees de la competition). Utilisees aussi par le post mortem.");

	// --- Corrections ignorees et liste du championnat ------------------------------
	for (const std::string& message : m_state.correctionMessages)
		ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", message.c_str());

	const auto& all = corrections.GetCorrections();
	char listHeader[96];
	std::snprintf(listHeader, sizeof(listHeader), "Toutes les corrections du championnat (%d)###AllCorrections", static_cast<int>(all.size()));
	if (!all.empty() && ImGui::TreeNode(listHeader))
		{
		for (std::size_t i = 0; i < all.size(); ++i)
			{
			const WMPGCorrection& correction = all[i];
			ImGui::PushID(static_cast<int>(i));
			const std::string label = correction.playerName + " : " + WMPGCorrectionKindName(correction.kind) + " " + WMPGCorrectionValueName(correction.kind, correction.value)
				+ ", " + correction.RangeText() + (correction.forced ? " (forcee)" : "");
			if (ImGui::Selectable(label.c_str(), correction.playerId == player.id))
				if (const auto index = m_state.FindPlayerIndex(correction.playerId))
					m_state.selectedPlayer = index;
			ImGui::PopID();
			}
		ImGui::TreePop();
		}
	}
