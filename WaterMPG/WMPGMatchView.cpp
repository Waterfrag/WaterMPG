#include "WMPGMatchView.h"

#include "WMPGAppState.h"
#include "WMPGLineupOptimizer.h"
#include "WMPGMatchEngine.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace
	{
	const ImVec4 COLOR_GOOD(0.4f, 0.9f, 0.4f, 1.0f);
	const ImVec4 COLOR_WARNING(1.0f, 0.6f, 0.3f, 1.0f);
	const ImVec4 COLOR_BAD(1.0f, 0.4f, 0.4f, 1.0f);
	const ImVec4 COLOR_PENDING(0.6f, 0.6f, 0.7f, 1.0f);
	const ImVec4 COLOR_ESTIMATE(0.55f, 0.8f, 1.0f, 1.0f);   // Estimation (prediction du match en cours).

	const char* OriginName(WMPGLineupOrigin origin)
		{
		switch (origin)
			{
			case WMPGLineupOrigin::TacticalSub: return "Rempl. tactique";
			case WMPGLineupOrigin::LiveSub: return "Rempl. live";
			case WMPGLineupOrigin::Replacement: return "Remplacant";
			case WMPGLineupOrigin::Rotaldo: return "Rotaldo";
			default: return "";
			}
		}

	ImVec4 RatingColor(double rating)
		{
		if (rating >= 7.0) return COLOR_GOOD;
		if (rating >= 5.0) return ImGui::GetStyleColorVec4(ImGuiCol_Text);
		if (rating >= 4.0) return COLOR_WARNING;
		return COLOR_BAD;
		}

	std::string Name(const WMPGMatch& match, int player)
		{
		if (player < 0 || player >= static_cast<int>(match.players.size())) return "Rotaldo";
		return match.players[player].name;
		}

	// Detail du chemin vers le but MPG, refait comme WMPGMatchEngine : note finale courante
	// comparee a la moyenne des notes finales (joueurs notes) de chaque ligne adverse.
	// Issues du poste dans les simulations (occupant de la compo finale, remplacements compris), sur une
	// ligne par occupant ; vide s'il n'y a qu'une issue.
	std::string SlotOutcomesText(const WMPGLivePrediction& prediction, bool home, std::size_t slot, const WMPGMatch& match)
		{
		const auto& slots = prediction.slots[home ? 0 : 1];
		if (slot >= slots.size() || slots[slot].size() < 2) return {};
		char buffer[128];
		std::snprintf(buffer, sizeof(buffer), "Issues du poste sur %d simulations (compo finale) :", prediction.simulations);
		std::string text = buffer;
		for (const WMPGLivePrediction::SlotOutcome& outcome : slots[slot])
			{
			if (outcome.probability < 0.005) continue;
			std::snprintf(buffer, sizeof(buffer), "\n  %s %.0f %%", Name(match, outcome.player).c_str(), 100.0 * outcome.probability);
			text += buffer;
			}
		return text;
		}

	std::string OpponentPathDetail(const WMPGLineupEntry& entry, const WMPGTeamResult& opponent, bool winsTies, const WMPGMatchRules& rules)
		{
		static const std::vector<int> paths[4] = { {}, { 3, 2, 1, 0 }, { 2, 1, 0 }, { 1, 0 } };
		static const char* lineNames[4] = { "gardien", "defense", "milieu", "attaque" };
		char buffer[160];
		std::snprintf(buffer, sizeof(buffer), "Calcul avec notes reelles + estimees : note finale %.2f (note %.2f, bonus %+.1f)",
			entry.finalRating, entry.rating, entry.bonus);
		std::string detail = buffer;

		const int line = static_cast<int>(entry.line);
		if (line == 0) return detail + "\nGardien : pas de but MPG.";
		if (entry.goals > 0) return detail + "\nBut reel : pas de but MPG.";
		if (entry.finalRating < rules.mpgGoalMinimumRating - 1e-6)
			{
			std::snprintf(buffer, sizeof(buffer), "\nNote finale < %.1f : pas de tentative.", rules.mpgGoalMinimumRating);
			return detail + buffer;
			}

		double total[4] = {}, count[4] = {};
		for (const WMPGLineupEntry& e : opponent.lineup)
			if (!e.pending)
				{
				total[static_cast<int>(e.line)] += e.finalRating;
				count[static_cast<int>(e.line)] += 1.0;
				}

		double current = entry.finalRating;
		int passed = 0;
		for (int opponentLine : paths[line])
			{
			if (count[opponentLine] <= 0.0)
				std::snprintf(buffer, sizeof(buffer), "\n%.2f vs %s : aucun joueur note -> franchie", current, lineNames[opponentLine]);
			else
				{
				const double average = total[opponentLine] / count[opponentLine];
				const bool passes = average < current - 1e-6 || (std::fabs(average - current) <= 1e-6 && winsTies);
				std::snprintf(buffer, sizeof(buffer), "\n%.2f vs %s %.2f -> %s", current, lineNames[opponentLine], average,
					passes ? "franchie" : (std::fabs(average - current) <= 1e-6 ? "arrete (egalite perdue)" : "arrete"));
				detail += buffer;
				if (!passes) return detail;
				}
			if (count[opponentLine] <= 0.0) detail += buffer;
			passed++;
			current -= passed == 1 ? rules.firstLineMalus : rules.nextLineMalus;
			}
		if (entry.mpgGoalCanceled) return detail + "\nBut MPG annule (Arret MPG ou Valise).";
		return detail + "\nBut MPG.";
		}
	}

void WMPGDrawMatchTeam(const char* id, const WMPGTeamResult& team, const WMPGTeamSheet& sheet, const WMPGMatch& match,
	const std::string& teamName, WMPGAppState& state, const WMPGLivePrediction* prediction,
	const WMPGMatchResult* estimatedResult, const WMPGMatchRules* rules)
	{
	const bool homeSide = &sheet == &match.home;
	// Match non joue en entier : le moteur franchit d'office une ligne adverse encore en attente
	// (ex. gardien pas encore note), ses buts MPG ne sont donc que provisoires.
	bool matchOpen = false;
	for (const WMPGMatchPlayer& p : match.players)
		if (p.state == WMPGPerformanceState::Pending || p.matchLive) { matchOpen = true; break; }

	ImGui::Text("%s (%s)", teamName.c_str(), sheet.composition.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("moyenne %.2f", team.average);

	if (team.effectiveBonus != WMPGBonus::None)
		{
		ImGui::SameLine();
		ImGui::TextColored(COLOR_GOOD, "%s%s", WMPGBonusName(team.effectiveBonus), team.bonusStolen ? " (vole par Miroir)" : "");
		}
	else if (sheet.bonus != WMPGBonus::None)
		{
		ImGui::SameLine();
		ImGui::TextColored(COLOR_BAD, "%s perdu", WMPGBonusName(sheet.bonus));
		}

	ImGui::TextDisabled("Buts%s : %d reel(s), %d MPG - CSC concedes : %d (+%d par les Rotaldos) - buts adverses annules : %d (Arret MPG), %d (Valise)",
		matchOpen ? " (etat actuel, lignes en attente franchies d'office)" : "", team.realGoals, team.mpgGoals, team.ownGoalsConceded, team.rotaldoOwnGoals, team.keeperSaves, team.valiseCancels);
	if (prediction && prediction->valid)
		{
		ImGui::TextColored(COLOR_ESTIMATE, "Prevu : %.1f buts dont %.1f reel(s) et %.1f MPG", homeSide ? prediction->homeGoals : prediction->awayGoals,
			homeSide ? prediction->homeRealGoals : prediction->awayRealGoals, homeSide ? prediction->homeMpgGoals : prediction->awayMpgGoals);
		}

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	const bool withPrediction = prediction && prediction->valid;
	if (!ImGui::BeginTable(id, withPrediction ? 9 : 8, flags))
		return;

	ImGui::TableSetupColumn("Poste");
	ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Note");
	ImGui::TableSetupColumn("Bonus");
	ImGui::TableSetupColumn("Finale");
	ImGui::TableSetupColumn("Buts");
	if (withPrediction) ImGui::TableSetupColumn("P(but)");
	ImGui::TableSetupColumn("But MPG");
	ImGui::TableSetupColumn("Info");
	ImGui::TableHeadersRow();

	for (std::size_t i = 0; i < team.lineup.size(); ++i)
		{
		const WMPGLineupEntry& entry = team.lineup[i];
		// Titulaire absent dont le remplacant n'a pas encore joue : case en attente, sans joueur. Pendant le
		// match, on y montre l'entrant du calcul avec notes estimees (meme case), ou son Rotaldo.
		const bool waitingSlot = entry.pending && entry.player < 0 && entry.origin == WMPGLineupOrigin::Replacement;
		const WMPGTeamResult* estimatedTeam = estimatedResult && matchOpen ? (homeSide ? &estimatedResult->home : &estimatedResult->away) : nullptr;
		const WMPGLineupEntry* slotEstimate = waitingSlot && estimatedTeam && i < estimatedTeam->lineup.size() ? &estimatedTeam->lineup[i] : nullptr;
		const int shown = slotEstimate ? slotEstimate->player : entry.player;   // Joueur affiche sur la ligne.
		const std::string slotOutcomes = withPrediction && matchOpen ? SlotOutcomesText(*prediction, homeSide, i, match) : std::string();
		const bool rotaldo = entry.origin == WMPGLineupOrigin::Rotaldo || (slotEstimate && slotEstimate->origin == WMPGLineupOrigin::Rotaldo);
		const WMPGMatchPlayer* player = !rotaldo && shown >= 0 && shown < static_cast<int>(match.players.size()) ? &match.players[shown] : nullptr;
		// Estimation affichee si la prestation n'est pas definitive (pas encore notee, ou match reel en cours).
		const WMPGLivePrediction::PlayerEstimate* estimated = withPrediction && player && !rotaldo && (entry.pending || player->matchLive)
			? prediction->Find(&sheet == &match.home, shown) : nullptr;
		const bool estimate = estimated != nullptr;
		const bool hasRealRating = estimate && shown < static_cast<int>(prediction->realRating.size()) && prediction->realRating[shown] >= 0.0;
		const int column = withPrediction ? 1 : 0;   // Decalage des colonnes apres P(but).
		auto estimateTooltip = [&]()
			{
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Estimation sur %d simulations\n"
					"Joue son match reel : %.0f %% (note %.2f, la meme dans les deux equipes)\n"
					"Dans la compo finale : %.0f %% (note finale moyenne %.2f) - sorti en remplacement tactique : %.0f %%\n"
					"But reel : %.0f %% - but MPG : %.0f %% - buts reels attendus %.2f (probabilites : absence comprise)",
					prediction->simulations, 100.0 * prediction->playProbability[shown], hasRealRating ? prediction->realRating[shown] : 0.0,
					100.0 * estimated->onPitch, estimated->finalRating, 100.0 * estimated->tacticalOut,
					100.0 * estimated->goal, 100.0 * estimated->mpgGoal, estimated->realGoals);
			};

		ImGui::TableNextRow();
		ImGui::PushID(static_cast<int>(i));

		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(WMPGPositionShortName(entry.line));

		ImGui::TableSetColumnIndex(1);
		std::string name = rotaldo ? "Rotaldo" : waitingSlot && !slotEstimate ? "Remplacant en attente" : Name(match, shown);
		if (shown >= 0 && shown == sheet.captain) name += " (C)";
		if (rotaldo) ImGui::TextColored(slotEstimate ? COLOR_ESTIMATE : COLOR_BAD, "%s", name.c_str());
		else if (!player) ImGui::TextColored(COLOR_PENDING, "%s", name.c_str());
		else
			{
			const auto index = state.FindPlayerIndex(player->id);
			if (slotEstimate) ImGui::PushStyleColor(ImGuiCol_Text, COLOR_ESTIMATE);
			if (ImGui::Selectable(name.c_str(), index && state.selectedPlayer == index, ImGuiSelectableFlags_SpanAllColumns) && index)
				state.selectedPlayer = index;
			if (slotEstimate) ImGui::PopStyleColor();
			}
		if ((slotEstimate || !slotOutcomes.empty()) && ImGui::IsItemHovered())
			{
			std::string tooltip = slotEstimate ? std::string("Remplacant en attente de son match : entrant du calcul avec notes reelles + estimees")
				+ (rotaldo ? " (aucun remplacant ne joue : Rotaldo)." : ".") : std::string();
			if (!slotOutcomes.empty()) tooltip += (tooltip.empty() ? "" : "\n\n") + slotOutcomes;
			ImGui::SetTooltip("%s", tooltip.c_str());
			}

		ImGui::TableSetColumnIndex(2);
		// Note : prestation reelle attendue (independante des compos). Finale : moyenne dans la compo finale.
		if (slotEstimate && rotaldo) ImGui::TextColored(COLOR_ESTIMATE, "%.1f", slotEstimate->rating);
		else if (entry.pending && hasRealRating)
			{
			ImGui::TextColored(COLOR_ESTIMATE, "%.1f", prediction->realRating[shown]);
			estimateTooltip();
			}
		else if (entry.pending) ImGui::TextColored(COLOR_PENDING, "...");
		else ImGui::TextColored(RatingColor(entry.rating), "%.1f", entry.rating);

		ImGui::TableSetColumnIndex(3);
		if (std::abs(entry.bonus) > 1e-9)
			{
			ImGui::TextColored(entry.bonus > 0.0 ? COLOR_GOOD : COLOR_BAD, "%+.1f", entry.bonus);
			if (ImGui::IsItemHovered())
				{
				std::string detail;
				char line[64];
				auto add = [&](const char* label, double value)
					{
					if (std::abs(value) < 1e-9) return;
					snprintf(line, sizeof(line), "%s : %+.1f\n", label, value);
					detail += line;
					};
				add("Defense", entry.defenseBonus);
				add("Capitaine", entry.captainBonus);
				add("Bonus", entry.specialBonus);
				add("Changement de poste", entry.positionPenalty);
				ImGui::SetTooltip("%s", detail.c_str());
				}
			}

		// Entree du meme joueur dans le calcul avec notes reelles + estimees (absente s'il y est remplace).
		// Case en attente : entrant de la meme case.
		const WMPGLineupEntry* estimatedEntry = slotEstimate;
		if (!estimatedEntry && estimatedResult && matchOpen && player && !rotaldo)
			for (const WMPGLineupEntry& e : (homeSide ? estimatedResult->home : estimatedResult->away).lineup)
				if (e.player == shown) { estimatedEntry = &e; break; }
		// Joueur absent du calcul avec notes estimees (P(jouer) < 50 %) : entrant de sa case (remplacant
		// prevu, banc ou Rotaldo), dont la note estimee tient lieu de note finale de la ligne.
		const WMPGLineupEntry* slotReplacement = !estimatedEntry && player && !rotaldo && estimatedTeam && i < estimatedTeam->lineup.size()
			? &estimatedTeam->lineup[i] : nullptr;
		const std::string replacementName = !slotReplacement ? std::string()
			: slotReplacement->origin == WMPGLineupOrigin::Rotaldo ? std::string("Rotaldo") : Name(match, slotReplacement->player);

		ImGui::TableSetColumnIndex(4);
		if (slotEstimate && rotaldo)
			{
			ImGui::TextColored(COLOR_ESTIMATE, "%.1f", slotEstimate->finalRating);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Calcul avec notes reelles + estimees : aucun remplacant ne joue, Rotaldo.");
			}
		else if (estimatedResult && matchOpen && player && !rotaldo)
			{
			// Meme calcul que le score et la colonne But MPG : la note finale d'un joueur deja note
			// peut encore changer (bonus de defense, capitaine, remplacements des coequipiers en attente).
			if (estimatedEntry) ImGui::TextColored(COLOR_ESTIMATE, "%.1f", estimatedEntry->finalRating);
			else if (slotReplacement) ImGui::TextColored(COLOR_ESTIMATE, "%.1f*", slotReplacement->finalRating);
			else ImGui::TextColored(COLOR_ESTIMATE, "-");
			if (ImGui::IsItemHovered())
				{
				if (estimatedEntry)
					{
					char average[64] = "";
					if (estimate && estimated->finalRating >= 0.0)
						std::snprintf(average, sizeof(average), "\nMoyenne sur les simulations : %.2f", estimated->finalRating);
					ImGui::SetTooltip("Calcul avec notes reelles + estimees : note %.2f, bonus %+.1f -> finale %.2f%s",
						estimatedEntry->rating, estimatedEntry->bonus, estimatedEntry->finalRating, average);
					}
				else if (slotReplacement)
					ImGui::SetTooltip("Absent dans le calcul avec notes estimees (P(jouer) < 50 %%) : remplace par %s\n(note %.2f, bonus %+.1f -> finale %.2f).%s%s",
						replacementName.c_str(), slotReplacement->rating, slotReplacement->bonus, slotReplacement->finalRating,
						slotOutcomes.empty() ? "" : "\n\n", slotOutcomes.c_str());
				else ImGui::SetTooltip("Absent dans le calcul avec notes estimees (P(jouer) < 50 %%) : remplace.");
				}
			}
		else if (entry.pending && estimate && estimated->finalRating >= 0.0)
			{
			ImGui::TextColored(COLOR_ESTIMATE, "%.1f", estimated->finalRating);
			estimateTooltip();
			}
		else if (entry.pending) ImGui::TextColored(COLOR_PENDING, "...");
		else ImGui::TextColored(RatingColor(entry.finalRating), "%.1f", entry.finalRating);

		ImGui::TableSetColumnIndex(5);
		if (entry.goals > 0 || entry.canceledGoals > 0)
			{
			ImGui::Text("%d", entry.goals);
			if (entry.canceledGoals > 0)
				{
				ImGui::SameLine();
				ImGui::TextColored(COLOR_BAD, "(%d annule)", entry.canceledGoals);
				}
			}

		if (withPrediction)
			{
			ImGui::TableSetColumnIndex(6);
			if (estimate)
				{
				ImGui::TextColored(COLOR_ESTIMATE, "%.0f %%", 100.0 * estimated->goal);
				estimateTooltip();
				}
			}

		ImGui::TableSetColumnIndex(6 + column);
		// But MPG : estimation tant que le match MPG n'est pas joue en entier, meme pour un joueur deja note.
		const WMPGLivePrediction::PlayerEstimate* mpgEstimate = estimated;
		if (!mpgEstimate && withPrediction && matchOpen && player && !rotaldo)
			mpgEstimate = prediction->Find(&sheet == &match.home, shown);
		if (estimatedResult && matchOpen && player && !rotaldo)
			{
			// Calcul avec notes reelles + estimees : note finale (bonus, remplacements, changement de poste
			// compris) comparee a la moyenne des notes finales de chaque ligne adverse.
			std::string detail;
			if (!estimatedEntry)
				{
				ImGui::TextColored(COLOR_ESTIMATE, "remplace");
				detail = "Absent dans le calcul avec notes estimees (P(jouer) < 50 %) : remplace" + (replacementName.empty() ? std::string() : " par " + replacementName) + ".";
				}
			else
				{
				const WMPGLineupEntry& e = *estimatedEntry;
				if (e.mpgGoal && !e.mpgGoalCanceled) ImGui::TextColored(COLOR_ESTIMATE, "BUT MPG");
				else if (e.mpgGoal) ImGui::TextColored(COLOR_ESTIMATE, "annule");
				else if (e.goals > 0) ImGui::TextColored(COLOR_ESTIMATE, "but reel");
				else if (e.linesToPass > 0) ImGui::TextColored(COLOR_ESTIMATE, "%d / %d", e.linesPassed, e.linesToPass);
				else ImGui::TextColored(COLOR_ESTIMATE, "-");
				detail = OpponentPathDetail(e, homeSide ? estimatedResult->away : estimatedResult->home, homeSide || match.tieBreak == WMPGTieBreak::Attacker,
					rules ? *rules : WMPGMatchRules{});
				}
			if (ImGui::IsItemHovered())
				{
				if (mpgEstimate)
					{
					char line[96];
					std::snprintf(line, sizeof(line), "\n\nBut MPG sur %d simulations : %.0f %%", prediction->simulations, 100.0 * mpgEstimate->mpgGoal);
					detail += line;
					}
				ImGui::SetTooltip("%s", detail.c_str());
				}
			}
		else if (mpgEstimate)
			{
			ImGui::TextColored(COLOR_ESTIMATE, "%.0f %%", 100.0 * mpgEstimate->mpgGoal);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("But MPG sur %d simulations : %.0f %%%s", prediction->simulations, 100.0 * mpgEstimate->mpgGoal,
					entry.mpgGoal && !entry.mpgGoalCanceled ? "\nBut MPG si les lignes adverses encore en attente sont franchies d'office." : "");
			}
		else if (entry.mpgGoal && !entry.mpgGoalCanceled) ImGui::TextColored(COLOR_GOOD, "BUT MPG");
		else if (entry.mpgGoal) ImGui::TextColored(COLOR_BAD, "annule");
		else if (entry.linesToPass > 0 && !entry.pending && entry.goals == 0 && !rotaldo)
			ImGui::TextDisabled("%d / %d", entry.linesPassed, entry.linesToPass);

		ImGui::TableSetColumnIndex(7 + column);
		std::string info = OriginName(entry.origin);
		if (entry.replaced >= 0 && entry.origin != WMPGLineupOrigin::Starter)
			info += " de " + Name(match, entry.replaced);
		if (player && entry.pending && !player->matchTime.empty())
			info += (info.empty() ? "" : ", ") + player->matchTime;
		if (slotReplacement)
			info += (info.empty() ? "" : ", ") + std::string("remplace par ") + replacementName + " (estime)";
		else if (slotEstimate)
			info += " (estime)";
		ImGui::TextDisabled("%s", info.c_str());

		ImGui::PopID();
		}

	ImGui::EndTable();
	}
