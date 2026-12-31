#include "WMPGPreparationPanel.h"

#include "WMPGAppState.h"
#include "WMPGDistributionView.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace
	{
	const ImVec4 COLOR_GOOD(0.4f, 0.9f, 0.4f, 1.0f);
	const ImVec4 COLOR_WARNING(1.0f, 0.6f, 0.3f, 1.0f);
	const ImVec4 COLOR_BAD(1.0f, 0.4f, 0.4f, 1.0f);

	// Poste (G, D, M, A) du slot-ieme titulaire d'une formation ("343" : 1 G, 3 D, 4 M, 3 A).
	const char* LineShortName(int slot, const std::string& composition)
		{
		WMPGComposition counts;
		if (!WMPGParseComposition(composition, counts)) return "";
		int index = 0;
		for (int line = 0; line < 4; ++line)
			for (int i = 0; i < counts[line]; ++i, ++index)
				if (index == slot)
					return WMPGPositionShortName(static_cast<WMPGPlayerPosition>(line));
		return "";
		}

	void DrawEvaluation(const WMPGLineupEvaluation& evaluation, bool knockout = false)
		{
		// Elimination directe : un nul = une chance sur deux de se qualifier.
		if (knockout) ImGui::Text("Qualification %.0f %%", 100.0 * (evaluation.win + 0.5 * evaluation.draw));
		else ImGui::Text("%.2f pts attendus", evaluation.expectedPoints);
		WMPGDistributionTooltip(evaluation.distribution, WMPGMatchNoteStyle("Matchs simules de cette compo"));
		ImGui::SameLine();
		ImGui::TextDisabled("(V %.0f%%  N %.0f%%  D %.0f%%, buts %.1f - %.1f)", evaluation.win * 100.0, evaluation.draw * 100.0, evaluation.loss * 100.0,
			evaluation.goalsFor, evaluation.goalsAgainst);
		}
	}

bool WMPGPreparationPanel::IsKnockout() const
	{
	const auto& day = m_state.engine.GetDataSet().matchDay;
	return day && day->tournament;
	}

WMPGPreparationPanel::WMPGPreparationPanel(WMPGAppState& state)
	: Water::WUIPanel("PreparationPanel", "Preparation du match", false),
	m_state(state)
	{
	}

WMPGPreparationPanel::~WMPGPreparationPanel()
	{
	CancelComputation();
	}

void WMPGPreparationPanel::StartComputation(bool newPlayoffPlan)
	{
	CancelComputation();

	const WMPGMercatoEngine& engine = m_state.engine;
	if (!engine.HasData() || !engine.GetDataSet().matchDay)
		return;

	// Copies : le calcul ne doit pas dependre des donnees affichees (rechargement possible).
	// L'optimiseur, lui, n'est pas copie : ses parametres sont relus par le thread (debut
	// d'Optimize, previsions des journees suivantes) sans synchronisation avec leur edition
	// dans Parametres > Composition. Un reglage modifie en cours de calcul n'est donc pas
	// garanti : relancer le calcul apres avoir change les reglages.
	auto dataSet = std::make_shared<WMPGMercatoDataSet>(engine.GetDataSet());
	auto cancel = std::make_shared<std::atomic<bool>>(false);
	const WMPGLineupOptimizer* optimizer = &m_state.engine.GetLineupOptimizers().Selected();

	const auto known = newPlayoffPlan ? std::nullopt : m_state.GetPlayoffBonuses();
	std::optional<std::map<WMPGBonus, int>> choice;
	if (const auto* keep = m_state.GetPlayoffChoice()) choice = *keep;
	m_choiceVersion = m_state.playoffChoiceVersion;
	auto progress = std::make_shared<std::atomic<int>>(0);
	auto progressTotal = std::make_shared<std::atomic<int>>(0);

	m_cancel = cancel;
	m_progress = progress;
	m_progressTotal = progressTotal;
	auto draft = std::make_shared<std::promise<WMPGLineupPlan>>();
	m_draftFuture = draft->get_future();
	m_future = std::async(std::launch::async, [dataSet, cancel, optimizer, known, choice, progress, progressTotal, draft]()
		{
		auto optimize = [&]()
			{
			WMPGLineupInput input{ *dataSet, *dataSet->matchDay, cancel.get() };
			input.threads = 0;   // Calcul seul : scenarios evalues sur tous les coeurs.
			return optimizer->Optimize(input);
			};
		// Ligue avec playoffs : bonus a garder (saisons simulees, long), puis la compo de la journee. En attendant,
		// compo provisoire sans bonus : tout le stock est reserve, aucun conseil qui pourrait s'inverser ensuite.
		Result result;
		if (known) result.playoffBonuses = *known;
		else if (optimizer->NeedsPlayoffBonusPlan(*dataSet, *dataSet->matchDay))
			{
			dataSet->matchDay->playoffReserve = dataSet->matchDay->availableBonuses;
			draft->set_value(optimize());
			dataSet->matchDay->playoffReserve.reset();
			WMPGLeagueAnalysisInput season{ *dataSet, *dataSet->matchDay, cancel.get() };
			season.progress = progress.get();
			season.progressTotal = progressTotal.get();
			season.playoffChoice = choice ? &*choice : nullptr;
			result.playoffBonuses = optimizer->PlanPlayoffBonuses(season);
			}
		if (result.playoffBonuses.valid) dataSet->matchDay->playoffReserve = result.playoffBonuses.Chosen().keep;
		progressTotal->store(0);
		result.plan = optimize();
		return result;
		});
	}

// Bloquant : attend que le thread ait vu la demande d'arret (l'optimiseur la teste regulierement).
void WMPGPreparationPanel::CancelComputation()
	{
	if (m_cancel) m_cancel->store(true);
	if (m_future.valid()) m_future.wait();
	m_future = {};
	m_draftFuture = {};
	m_cancel.reset();
	}

void WMPGPreparationPanel::PollComputation()
	{
	if (m_draftFuture.valid() && m_draftFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
		// Promesse abandonnee : pas de compo provisoire pour ce calcul.
		try { m_plan = m_draftFuture.get(); m_playoffBonuses = {}; m_draft = true; m_selectedComposition.clear(); }
		catch (const std::future_error&) {}
		}
	if (!m_future.valid() || m_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	Result result = m_future.get();
	const bool cancelled = m_cancel && m_cancel->load();
	m_cancel.reset();

	if (!cancelled)
		{
		m_plan = std::move(result.plan);
		m_draft = false;
		m_playoffBonuses = std::move(result.playoffBonuses);
		m_state.SetPlayoffBonuses(m_playoffBonuses, m_generation);
		m_selectedComposition.clear();
		}
	}

std::string WMPGPreparationPanel::PlayerName(const std::string& id) const
	{
	if (id.empty()) return "-";
	const WMPGPlayerProfile* player = m_state.engine.GetDataSet().FindPlayer(id);
	return player ? player->GetDisplayName() : id;
	}

std::string WMPGPreparationPanel::LineupText(const WMPGMatchDay& day, const WMPGLineupIds& lineup) const
	{
	std::string text = "Compo " + lineup.composition + " - J" + std::to_string(day.divisionGameweek) + " contre " + day.TeamName(day.opponentTeamId) + "\n";

	for (std::size_t i = 0; i < lineup.starters.size(); ++i)
		text += std::string(LineShortName(static_cast<int>(i), lineup.composition)) + "\t" + PlayerName(lineup.starters[i])
			+ (lineup.starters[i] == lineup.captain ? " (C)" : "") + "\n";

	text += "Banc :";
	for (const std::string& id : lineup.bench) text += " " + PlayerName(id) + ",";
	text += "\n";

	for (const WMPGLineupIds::Sub& sub : lineup.tacticalSubs)
		{
		char threshold[16];
		snprintf(threshold, sizeof(threshold), "%.1f", sub.threshold);
		text += "Remplacement : " + PlayerName(sub.sub) + " remplace " + PlayerName(sub.starter) + " si sa note est inferieure a " + threshold + "\n";
		}

	if (const WMPGLiveSubPlan* live = m_plan ? SelectedLiveSubs() : nullptr; live && !live->rules.empty())
		{
		text += IsLiveSelected() ? "Mode live, remplacements :\n" : "En mode live, a la place des remplacements tactiques :\n";
		for (const WMPGLiveSubRule& rule : live->rules) text += "  " + LiveSubText(rule) + "\n";
		}

	if (lineup.bonus != WMPGBonus::None && !m_draft)
		text += std::string("Bonus : ") + WMPGBonusName(lineup.bonus) + (lineup.bonusTarget.empty() ? "" : " sur " + PlayerName(lineup.bonusTarget)) + "\n";

	return text;
	}

void WMPGPreparationPanel::DrawContent()
	{
	PollComputation();

	const WMPGMercatoEngine& engine = m_state.engine;

	if (!engine.HasData())
		{
		ImGui::TextDisabled("Aucune donnee chargee.");
		return;
		}

	const auto& matchDay = engine.GetDataSet().matchDay;
	if (!matchDay)
		{
		const std::string& reason = engine.GetDataSet().matchDayMissingReason;
		ImGui::TextDisabled("Preparation de match indisponible.");
		ImGui::TextWrapped("%s", reason.empty() ? "Simulation, ligue sans token ou tournoi non rejoint." : reason.c_str());
		return;
		}

	const WMPGMatchDay& day = *matchDay;

	// Nouveau chargement ou correction manuelle (inputGeneration) : nouveau calcul. Le test
	// n'est fait que quand l'onglet est visible : le calcul demarre a la premiere ouverture.
	if (m_generation != m_state.inputGeneration)
		{
		m_generation = m_state.inputGeneration;
		m_plan.reset();
		if (!day.divisionMatchId.empty())
			StartComputation();
		}
	else if (m_choiceVersion != m_state.playoffChoiceVersion && !day.divisionMatchId.empty())
		{
		m_draft = true;   // Le conseil de bonus affiche ne vaut plus.
		StartComputation();
		}

	DrawHeader(day);

	if (day.divisionMatchId.empty())
		{
		ImGui::TextDisabled(day.phase == WMPGLeaguePhase::Mercato ? "La saison n'a pas commence : pas de match a preparer."
			: day.phase == WMPGLeaguePhase::Finished ? "Saison terminee : pas de match a preparer." : "Prochain match introuvable.");
		return;
		}

	ImGui::Separator();

	const bool running = m_future.valid();
	ImGui::BeginDisabled(running);
	if (ImGui::Button("Calculer la compo"))
		StartComputation(true);
	ImGui::EndDisabled();
	ImGui::SetItemTooltip("Relance la simulation (les reglages sont dans Parametres > Composition).");

	if (running)
		{
		ImGui::SameLine();
		if (const int total = m_progressTotal ? m_progressTotal->load() : 0; total > 0)
			ImGui::TextDisabled("Bonus a garder pour les playoffs : %d / %d...", m_progress->load(), total);
		else
			ImGui::TextDisabled("Calcul en cours...");
		ImGui::SameLine();
		if (ImGui::SmallButton("Annuler"))
			CancelComputation();
		}

	if (!m_plan)
		return;

	const WMPGLineupPlan& plan = *m_plan;

	if (plan.valid)
		{
		ImGui::SameLine();
		if (ImGui::Button("Copier la compo"))
			ImGui::SetClipboardText(LineupText(day, SelectedLineup()).c_str());
		ImGui::SetItemTooltip("Copie la compo affichee dans l'onglet Compo en texte, a reporter dans l'application MPG.");

		ImGui::SameLine();
		ImGui::TextDisabled("%d simulations, %.0f ms", plan.simulations, plan.milliseconds);
		}

	if (m_draft)
		ImGui::TextColored(COLOR_WARNING, running ? "Compo provisoire, sans conseil de bonus : le choix des bonus a jouer ou a garder pour les playoffs est en cours de calcul (une a deux minutes la premiere fois)."
			: "Calcul des bonus interrompu : aucun conseil de bonus. \"Calculer la compo\" pour le relancer.");
	for (const std::string& message : plan.messages)
		ImGui::TextColored(COLOR_WARNING, "%s", message.c_str());

	if (!plan.valid)
		return;

	if (!plan.diagnostics.empty() && ImGui::CollapsingHeader("Robustesse et validation"))
		for (const auto& row : plan.diagnostics) ImGui::TextWrapped("%s", row.c_str());
	DrawRecommendation(day);
	}

void WMPGPreparationPanel::DrawHeader(const WMPGMatchDay& day)
	{
	ImGui::Text("Etape : %s", WMPGLeaguePhaseName(day.phase));

	if (day.divisionMatchId.empty())
		return;

	const std::string me = day.TeamName(day.myTeamId);
	const std::string opponent = day.TeamName(day.opponentTeamId);

	ImGui::Text("J%d (journee reelle %d) : %s - %s", day.divisionGameweek, day.realGameweek,
		day.home ? me.c_str() : opponent.c_str(), day.home ? opponent.c_str() : me.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("(%s, %d journee(s) restante(s), egalite de but MPG : %s)", day.home ? "domicile" : "exterieur", day.RemainingGameweeks(),
		day.tieBreak == WMPGTieBreak::Home ? "equipe a domicile" : "attaquant");

	std::string bonuses;
	for (const auto& [bonus, stock] : day.availableBonuses)
		if (stock > 0)
			bonuses += std::string(bonuses.empty() ? "" : ", ") + WMPGBonusName(bonus) + (stock > 1 ? " x" + std::to_string(stock) : "");
	ImGui::TextWrapped("Bonus disponibles : %s", bonuses.empty() ? "aucun" : bonuses.c_str());
	}

void WMPGPreparationPanel::DrawRecommendation(const WMPGMatchDay& day)
	{
	const WMPGLineupPlan& plan = *m_plan;

	ImGui::Separator();
	ImGui::Text("Compo recommandee : %s", plan.lineup.composition.c_str());
	ImGui::SameLine();
	if (m_draft)
		ImGui::TextColored(COLOR_WARNING, m_future.valid() ? "bonus : calcul en cours..." : "bonus : non calcule");
	else if (plan.lineup.bonus != WMPGBonus::None)
		ImGui::TextColored(COLOR_GOOD, "avec %s%s", WMPGBonusName(plan.lineup.bonus),
			plan.lineup.bonusTarget.empty() ? "" : (" sur " + PlayerName(plan.lineup.bonusTarget)).c_str());
	else
		ImGui::TextDisabled("sans bonus");

	DrawEvaluation(plan.evaluation, IsKnockout());
	if (!plan.liveLineups.empty()) DrawLiveComparison();

	if (plan.savedEvaluation && day.savedLineup)
		{
		const WMPGLineupIds& saved = *day.savedLineup;
		const bool savedBonus = saved.bonus != WMPGBonus::None;
		const std::string savedBonusText = savedBonus
			? "avec " + std::string(WMPGBonusName(saved.bonus)) + (saved.bonusTarget.empty() ? "" : " sur " + PlayerName(saved.bonusTarget))
			: "sans bonus";
		ImGui::TextDisabled("Compo enregistree sur MPG (%s) :", savedBonusText.c_str());
		ImGui::SameLine();
		DrawEvaluation(*plan.savedEvaluation, IsKnockout());

		// Comparaison a bonus egal : la compo recommandee peut garder le bonus pour plus tard.
		if (plan.savedEvaluationWithoutBonus)
			{
			const bool knockout = IsKnockout();
			auto value = [&](const WMPGLineupEvaluation& e)
				{
				char buffer[32];
				if (knockout) snprintf(buffer, sizeof(buffer), "%.0f %%", 100.0 * (e.win + 0.5 * e.draw));
				else snprintf(buffer, sizeof(buffer), "%.2f pts", e.expectedPoints);
				return std::string(buffer);
				};

			std::string text = "  A bonus egal : enregistree sans bonus " + value(*plan.savedEvaluationWithoutBonus)
				+ ", recommandee sans bonus " + value(plan.evaluationWithoutBonus);
			for (const WMPGLineupBonusOption& option : plan.bonuses)
				if (option.bonus == saved.bonus)
					text += ", recommandee " + std::string("avec ") + WMPGBonusName(option.bonus) + " " + value(option.evaluation);
			ImGui::TextDisabled("%s", text.c_str());
			}
		}
	else if (day.savedLineup)
		ImGui::TextDisabled("Compo enregistree sur MPG incomplete.");
	else
		ImGui::TextDisabled("Aucune compo enregistree sur MPG pour ce match.");

	if (ImGui::BeginTabBar("##PreparationTabs"))
		{
		if (ImGui::BeginTabItem("Compo"))
			{
			DrawCompositionSelector();
			const WMPGLineupIds& lineup = SelectedLineup();
			DrawLineupTable("##Starters", lineup, false);
			ImGui::Spacing();
			ImGui::TextUnformatted("Banc");
			DrawLineupTable("##Bench", lineup, true);
			ImGui::Spacing();
			if (!IsLiveSelected()) DrawSubs(lineup);
			DrawLiveSubs(day);
			ImGui::EndTabItem();
			}

		if (ImGui::BeginTabItem("Bonus"))
			{
			DrawBonuses();
			ImGui::EndTabItem();
			}

		if (ImGui::BeginTabItem("Formations"))
			{
			DrawCompositions();
			ImGui::EndTabItem();
			}

		if (ImGui::BeginTabItem("Effectif"))
			{
			ImGui::TextDisabled("Impact : points attendus apportes par le joueur (titulaire) ou gagnes / perdus en l'alignant (autres), mesures par simulation. Cliquer un joueur pour le detail.");
			if (ImGui::BeginChild("##MyForecastsChild", ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.55f), ImGuiChildFlags_ResizeY))
				DrawForecasts("##MyForecasts", 0, plan.myForecastCount, true);
			ImGui::EndChild();

			if (m_state.selectedPlayer)
				{
				const std::string& selectedId = m_state.engine.GetDataSet().players[*m_state.selectedPlayer].id;
				if (plan.FindImpact(selectedId))
					DrawExplanation(selectedId);
				}
			ImGui::EndTabItem();
			}

		if (ImGui::BeginTabItem("Adversaire"))
			{
			ImGui::Text("Compo probable de %s : %s", day.TeamName(day.opponentTeamId).c_str(), plan.opponentLineup.composition.c_str());
			ImGui::TextDisabled(day.opponentPreviousLineup ? "Formation reprise de son dernier match, joueurs choisis selon leur forme et leur statut."
				: "Formation et joueurs deduits de son effectif.");
			DrawLineupTable("##OpponentStarters", plan.opponentLineup, false);
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Effectif adverse"))
				DrawForecasts("##OpponentForecasts", plan.myForecastCount, static_cast<int>(plan.forecasts.size()), false);
			ImGui::EndTabItem();
			}

		if (day.savedLineup && ImGui::BeginTabItem("Compo MPG actuelle"))
			{
			DrawLineupTable("##SavedStarters", *day.savedLineup, false);
			ImGui::Spacing();
			ImGui::TextUnformatted("Banc");
			DrawLineupTable("##SavedBench", *day.savedLineup, true);
			DrawSubs(*day.savedLineup);
			ImGui::EndTabItem();
			}

		ImGui::EndTabBar();
		}
	}

void WMPGPreparationPanel::DrawLineupTable(const char* id, const WMPGLineupIds& lineup, bool bench)
	{
	const WMPGLineupPlan& plan = *m_plan;
	const WMPGMercatoDataSet& dataSet = m_state.engine.GetDataSet();
	const std::vector<std::string>& players = bench ? lineup.bench : lineup.starters;

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	if (!ImGui::BeginTable(id, 9, flags))
		return;

	ImGui::TableSetupColumn("Poste");
	ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Club");
	ImGui::TableSetupColumn("Affiche");
	ImGui::TableSetupColumn("Statut");
	ImGui::TableSetupColumn("Joue");
	ImGui::TableSetupColumn("Note att.");
	ImGui::TableSetupColumn("Buts att.");
	ImGui::TableSetupColumn("Role");
	ImGui::TableHeadersRow();

	for (std::size_t i = 0; i < players.size(); ++i)
		{
		const std::string& playerId = players[i];
		const WMPGLineupForecast* forecast = plan.FindForecast(playerId);

		ImGui::TableNextRow();
		ImGui::PushID(static_cast<int>(i));

		ImGui::TableSetColumnIndex(0);
		if (bench && forecast) ImGui::TextUnformatted(WMPGPositionShortName(forecast->position));
		else ImGui::TextUnformatted(LineShortName(static_cast<int>(i), lineup.composition));

		ImGui::TableSetColumnIndex(1);
		if (playerId.empty())
			ImGui::TextColored(COLOR_BAD, "(vide : Rotaldo)");
		else
			{
			const auto index = m_state.FindPlayerIndex(playerId);
			const bool selected = index && m_state.selectedPlayer == index;
			if (ImGui::Selectable(PlayerName(playerId).c_str(), selected, ImGuiSelectableFlags_SpanAllColumns) && index)
				m_state.selectedPlayer = index;
			}

		if (forecast)
			{
			ImGui::TableSetColumnIndex(2);
			ImGui::TextUnformatted(dataSet.GetClubName(forecast->clubId).c_str());

			ImGui::TableSetColumnIndex(3);
			if (forecast->opponentClubId.empty()) ImGui::TextDisabled("-");
			else ImGui::Text("%s %s", forecast->home ? "vs" : "@", dataSet.GetClubName(forecast->opponentClubId).c_str());

			ImGui::TableSetColumnIndex(4);
			if (forecast->availability == WMPGPlayerAvailability::Available) ImGui::TextDisabled("-");
			else ImGui::TextColored(forecast->availability == WMPGPlayerAvailability::Uncertain ? COLOR_WARNING : COLOR_BAD, "%s", WMPGAvailabilityName(forecast->availability));

			ImGui::TableSetColumnIndex(5);
			const double play = forecast->playProbability;
			ImGui::TextColored(play >= 0.75 ? COLOR_GOOD : play >= 0.4 ? COLOR_WARNING : COLOR_BAD, "%.0f%%", play * 100.0);

			ImGui::TableSetColumnIndex(6);
			ImGui::Text("%.1f", forecast->meanRating);

			ImGui::TableSetColumnIndex(7);
			ImGui::Text("%.2f", forecast->goalRate * forecast->playProbability);
			}

		ImGui::TableSetColumnIndex(8);
		std::string role;
		if (!playerId.empty() && playerId == lineup.captain) role += "Capitaine ";
		if (!playerId.empty() && playerId == lineup.bonusTarget && lineup.bonus == WMPGBonus::BoostOnePlayer) role += "McDo+ ";
		for (const WMPGLineupIds::Sub& sub : lineup.tacticalSubs)
			if (!playerId.empty() && (sub.starter == playerId || sub.sub == playerId))
				{
				role += "Rempl. tactique";
				break;
				}
		ImGui::TextUnformatted(role.c_str());

		ImGui::PopID();
		}

	ImGui::EndTable();
	}

void WMPGPreparationPanel::DrawSubs(const WMPGLineupIds& lineup)
	{
	if (lineup.tacticalSubs.empty())
		{
		ImGui::TextDisabled("Aucun remplacement tactique.");
		return;
		}

	ImGui::TextUnformatted("Remplacements tactiques");
	for (const WMPGLineupIds::Sub& sub : lineup.tacticalSubs)
		ImGui::BulletText("%s remplace %s si sa note est inferieure a %.1f", PlayerName(sub.sub).c_str(), PlayerName(sub.starter).c_str(), sub.threshold);
	}

std::string WMPGPreparationPanel::LiveSubText(const WMPGLiveSubRule& rule) const
	{
	const std::string starter = PlayerName(rule.starter);
	std::string text = "Avant " + WMPGKickoffText(rule.kickoff) + " : " + PlayerName(rule.sub) + " remplace " + starter;
	if (rule.threshold > 0.0)
		{
		char buffer[16];
		snprintf(buffer, sizeof(buffer), "%.1f", rule.threshold);
		text += std::string(" s'il n'a pas joue, ou s'il a moins de ") + buffer + " sans avoir marque";
		}
	else
		text += " s'il ne joue pas";
	if (rule.fallback) text += " (2e choix, si " + starter + " n'a pas deja ete remplace)";
	return text;
	}

// Meilleure compo en live contre compo recommandee en tactique, et titulaires qui changent.
void WMPGPreparationPanel::DrawLiveComparison()
	{
	const WMPGLineupPlan& plan = *m_plan;
	const WMPGLiveLineup& live = plan.liveLineups.front();
	const bool better = live.gain > live.margin, worse = live.gain < -live.margin;
	ImGui::TextColored(better ? COLOR_GOOD : worse ? COLOR_BAD : COLOR_WARNING,
		"Meilleure compo en live (%s) : %.2f pts contre %.2f pour la recommandee en tactique (ecart %+.2f, marge %.2f) : %s",
		live.lineup.composition.c_str(), live.live.evaluation.expectedPoints, live.recommended.expectedPoints, live.gain, live.margin,
		better ? "le live vaut mieux si tu peux suivre les matchs" : worse ? "garde le mode tactique" : "equivalent, garde le mode tactique");
	ImGui::SetItemTooltip("Memes simulations pour les deux, differentes de celles qui ont servi a les choisir. Meme bonus.\n"
		"Le live suppose que tu es present a chaque coup d'envoi et que les compos officielles sont connues.");

	auto missing = [&](const WMPGLineupIds& from, const WMPGLineupIds& in)
		{
		std::string text;
		for (const std::string& id : from.starters)
			if (!id.empty() && std::find(in.starters.begin(), in.starters.end(), id) == in.starters.end())
				text += (text.empty() ? "" : ", ") + PlayerName(id);
		return text;
		};
	const std::string in = missing(live.lineup, plan.lineup), out = missing(plan.lineup, live.lineup);
	if (!in.empty() || !out.empty())
		ImGui::TextWrapped("  Titulaires en live : %s, a la place de : %s", in.empty() ? "-" : in.c_str(), out.empty() ? "-" : out.c_str());
	}

void WMPGPreparationPanel::DrawLiveSubs(const WMPGMatchDay& day)
	{
	const WMPGLiveSubPlan* live = SelectedLiveSubs();
	if (!live) return;

	ImGui::Spacing();
	ImGui::TextUnformatted(IsLiveSelected() ? "Remplacements live" : "Remplacements live (a la place des tactiques)");
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	ImGui::SetItemTooltip("Cette ligue autorise le mode live : pour chaque match, on choisit entre remplacements tactiques et live.\n"
		"En live, aucun remplacement automatique (sauf le gardien) : un titulaire absent et non remplace devient un Rotaldo.\n"
		"Le remplacant peut venir de tout l'effectif, avant le coup d'envoi de son match. Chaque titulaire n'est remplace qu'une fois.\n"
		"Suivre la liste dans l'ordre : un remplacant deja entre n'est plus disponible pour les consignes suivantes.\n"
		"N'appliquer une consigne que si le remplacant est dans la compo officielle de son club.\n"
		"La simulation suppose que tu es present a chaque coup d'envoi et que les compos officielles sont connues.");

	const bool knockout = IsKnockout();
	auto value = [&](const WMPGLineupEvaluation& e) { return knockout ? 100.0 * (e.win + 0.5 * e.draw) : e.expectedPoints; };
	const double gain = value(live->evaluation) - value(live->tactical);
	const double noise = knockout ? 1.0 : 0.03;
	if (!IsLiveSelected()) ImGui::TextColored(gain > noise ? COLOR_GOOD : gain < -noise ? COLOR_BAD : COLOR_WARNING,
		knockout ? "Avec cette compo, live %.0f %% contre %.0f %% en tactique : %s" : "Avec cette compo, live %.2f pts contre %.2f en tactique : %s", value(live->evaluation), value(live->tactical),
		gain > noise ? "le live vaut mieux si tu peux suivre les matchs" : gain < -noise ? "garde les remplacements tactiques" : "equivalent, garde les remplacements tactiques");
	if (day.liveSubstitutesEnabled)
		ImGui::TextDisabled("La compo enregistree sur MPG est en mode live.");

	if (live->rules.empty())
		ImGui::TextDisabled("Aucun remplacement live utile (horaires inconnus ou aucun remplacant jouant apres un titulaire).");
	for (const WMPGLiveSubRule& rule : live->rules)
		{
		ImGui::BulletText("%s", LiveSubText(rule).c_str());
		ImGui::SameLine();
		ImGui::TextDisabled("%.0f %%", 100.0 * rule.share);
		ImGui::SetItemTooltip("Part des simulations ou ce remplacement est fait.");
		}

	std::string uncovered;
	for (const std::string& id : live->uncovered) uncovered += (uncovered.empty() ? "" : ", ") + PlayerName(id);
	if (!uncovered.empty())
		ImGui::TextColored(COLOR_WARNING, "Sans remplacant possible en live (Rotaldo s'ils ne jouent pas) : %s", uncovered.c_str());
	}

const WMPGLiveSubPlan* WMPGPreparationPanel::SelectedLiveSubs() const
	{
	const WMPGLineupPlan& plan = *m_plan;
	if (const WMPGLiveLineup* live = SelectedLive()) return &live->live;
	const WMPGLineupIds* selected = &SelectedLineup();
	for (const WMPGLineupCompositionOption& option : plan.compositions)
		if (option.lineup && &*option.lineup == selected)
			return option.live ? &*option.live : nullptr;
	return plan.live ? &*plan.live : nullptr;
	}

// Bonus a garder pour les playoffs : choix du calcul, ou une des combinaisons simulees.
void WMPGPreparationPanel::DrawPlayoffChoice()
	{
	const WMPGPlayoffBonusPlan& plan = m_playoffBonuses;
	const std::string automatic = "Automatique (" + WMPGBonusListText(plan.Recommended().keep) + ")";
	const std::string current = plan.manual ? WMPGBonusListText(plan.Chosen().keep) : automatic;

	ImGui::BeginDisabled(m_future.valid());
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24.0f);
	if (ImGui::BeginCombo("Bonus a garder", current.c_str(), ImGuiComboFlags_HeightLarge))
		{
		if (ImGui::Selectable(automatic.c_str(), !plan.manual)) m_state.SetPlayoffChoice(std::nullopt);
		ImGui::Separator();

		std::vector<std::size_t> order(plan.tried.size());
		for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
		std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return plan.tried[a].Value() > plan.tried[b].Value(); });
		if (ImGui::BeginTable("##PlayoffChoice", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit))
			{
			ImGui::TableSetupColumn("Garder");
			ImGui::TableSetupColumn("Titre (moyenne)");
			ImGui::TableSetupColumn("Rivaux jouent tout");
			ImGui::TableSetupColumn("Rivaux gardent aussi");
			ImGui::TableSetupColumn("Points saison");
			ImGui::TableHeadersRow();
			for (const std::size_t i : order)
				{
				const WMPGPlayoffBonusPlan::Option& option = plan.tried[i];
				ImGui::PushID(static_cast<int>(i));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (ImGui::Selectable(WMPGBonusListText(option.keep).c_str(), plan.manual == i, ImGuiSelectableFlags_SpanAllColumns)) m_state.SetPlayoffChoice(option.keep);
				ImGui::TableNextColumn(); ImGui::Text("%.1f %%", 100.0 * option.Value());
				ImGui::TableNextColumn(); ImGui::Text("%.1f %%", 100.0 * option.champion);
				ImGui::TableNextColumn(); ImGui::Text("%.1f %%", 100.0 * option.championRivalsKeep);
				ImGui::TableNextColumn(); ImGui::Text("%.1f", option.points);
				ImGui::PopID();
				}
			ImGui::EndTable();
			}
		ImGui::EndCombo();
		}
	ImGui::EndDisabled();
	ImGui::SetItemTooltip("Choix memorise pour cette ligue, repris par l'analyse de ligue. Des ecarts de titre d'un point ou moins ne sont pas significatifs.");
	if (!plan.manual && m_state.GetPlayoffChoice())
		ImGui::TextColored(COLOR_WARNING, "Le choix manuel (%s) n'est plus possible avec le stock actuel : choix du calcul.", WMPGBonusListText(*m_state.GetPlayoffChoice()).c_str());
	}

void WMPGPreparationPanel::DrawBonuses()
	{
	const WMPGLineupPlan& plan = *m_plan;

	ImGui::TextDisabled("Sans bonus :");
	ImGui::SameLine();
	DrawEvaluation(plan.evaluationWithoutBonus, IsKnockout());

	if (m_draft)
		{
		ImGui::TextDisabled(m_future.valid() ? "Bonus a jouer ou a garder : calcul en cours..." : "Bonus a jouer ou a garder : calcul interrompu.");
		return;
		}

	if (m_playoffBonuses.valid)
		{
		ImGui::TextWrapped("%s", WMPGPlayoffBonusSummary(m_playoffBonuses).c_str());
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", WMPGPlayoffBonusDetails(m_playoffBonuses).c_str());
		DrawPlayoffChoice();
		}

	if (plan.bonuses.empty())
		{
		ImGui::TextDisabled("Aucun bonus disponible.");
		return;
		}

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	if (!ImGui::BeginTable("##Bonuses", 9, flags))
		return;

	ImGui::TableSetupColumn("Bonus");
	ImGui::TableSetupColumn("Stock");
	ImGui::TableSetupColumn("Cible");
	ImGui::TableSetupColumn("Points att.");
	ImGui::TableSetupColumn("Gain");
	ImGui::TableSetupColumn("Gain requis");
	ImGui::TableSetupColumn("V / N / D");
	ImGui::TableSetupColumn("Matchs suivants");
	ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableHeadersRow();

	for (const WMPGLineupBonusOption& option : plan.bonuses)
		{
		ImGui::TableNextRow();

		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(WMPGBonusName(option.bonus));
		ImGui::SetItemTooltip("%s", WMPGBonusDescription(option.bonus));

		ImGui::TableSetColumnIndex(1);
		ImGui::Text("%d", option.stock);

		ImGui::TableSetColumnIndex(2);
		ImGui::TextUnformatted(option.target.empty() ? "-" : PlayerName(option.target).c_str());

		ImGui::TableSetColumnIndex(3);
		ImGui::Text("%.2f", option.evaluation.expectedPoints);
		WMPGDistributionTooltip(option.evaluation.distribution, WMPGMatchNoteStyle(std::string("Matchs simules avec ") + WMPGBonusName(option.bonus)));

		ImGui::TableSetColumnIndex(4);
		ImGui::TextColored(option.gain > 0.0 ? COLOR_GOOD : COLOR_BAD, "%+.2f", option.gain);

		ImGui::TableSetColumnIndex(5);
		if (option.reserved >= option.stock) ImGui::TextDisabled("-");
		else ImGui::Text("%.2f", option.requiredGain);

		ImGui::TableSetColumnIndex(6);
		ImGui::Text("%.0f / %.0f / %.0f %%", option.evaluation.win * 100.0, option.evaluation.draw * 100.0, option.evaluation.loss * 100.0);

		ImGui::TableSetColumnIndex(7);
		ImGui::TextDisabled("%s", option.futureText.empty() ? "-" : option.futureText.c_str());

		ImGui::TableSetColumnIndex(8);
		if (option.recommended) ImGui::TextColored(COLOR_GOOD, "Recommande");
		else if (!option.comment.empty()) ImGui::TextDisabled("%s", option.comment.c_str());
		else if (option.gain > 0.0) ImGui::TextDisabled("A garder pour plus tard");
		}

	ImGui::EndTable();

	ImGui::TextDisabled("Gain requis : ce que le bonus rapporterait en le gardant pour les matchs suivants (gains estimes ci-contre, decotes), et au moins le gain minimum. Choix fait avant audit. Les gains affiches sont reestimes sur les memes tirages, face a la feuille recommandee sans bonus (reference standard pour le 424).");
	}

const WMPGLiveLineup* WMPGPreparationPanel::SelectedLive() const
	{
	if (m_plan)
		for (const WMPGLiveLineup& live : m_plan->liveLineups)
			if (m_selectedComposition == LIVE_SELECTION + live.lineup.composition)
				return &live;
	return nullptr;
	}

const WMPGLineupIds& WMPGPreparationPanel::SelectedLineup() const
	{
	const WMPGLineupPlan& plan = *m_plan;
	if (const WMPGLiveLineup* live = SelectedLive()) return live->lineup;
	if (!m_selectedComposition.empty() && m_selectedComposition != plan.lineup.composition)
		for (const WMPGLineupCompositionOption& option : plan.compositions)
			if (option.composition == m_selectedComposition && option.lineup)
				return *option.lineup;
	return plan.lineup;
	}

// Choix de la formation affichee : la recommandee (bonus compris) ou une autre formation affinee.
void WMPGPreparationPanel::DrawCompositionSelector()
	{
	const WMPGLineupPlan& plan = *m_plan;
	const WMPGLiveLineup* live = SelectedLive();
	const std::string current = live ? std::string() : SelectedLineup().composition;

	ImGui::TextUnformatted("Formation :");
	for (const WMPGLineupCompositionOption& option : plan.compositions)
		{
		if (!option.lineup) continue;

		const bool recommended = option.composition == plan.lineup.composition;
		ImGui::SameLine();
		if (ImGui::RadioButton((option.composition + (recommended ? " (recommandee)" : "")).c_str(), option.composition == current))
			m_selectedComposition = option.composition;
		}

	if (!plan.liveLineups.empty())
		{
		ImGui::PushID("live");
		ImGui::TextUnformatted("En live :");
		ImGui::SetItemTooltip("Meilleurs titulaires de chaque formation pour le mode live : ceux qui jouent tot, couverts par des remplacants qui jouent plus tard.");
		for (const WMPGLiveLineup& option : plan.liveLineups)
			{
			ImGui::SameLine();
			if (ImGui::RadioButton((option.lineup.composition + (&option == &plan.liveLineups.front() ? " (meilleure)" : "")).c_str(), live == &option))
				m_selectedComposition = LIVE_SELECTION + option.lineup.composition;
			}
		ImGui::PopID();
		}
	if (live)
		{
		DrawEvaluation(live->live.evaluation, IsKnockout());
		ImGui::SameLine();
		ImGui::TextDisabled("(en live, meme bonus ; ecart %+.2f pt avec la recommandee en tactique, marge %.2f)", live->gain, live->margin);
		}

	if (live || current == plan.lineup.composition)
		return;

	for (const WMPGLineupCompositionOption& option : plan.compositions)
		if (option.composition == current)
			{
			DrawEvaluation(option.evaluation, IsKnockout());
			ImGui::SameLine();
			ImGui::TextDisabled("(sans bonus, ecart %+.2f pt avec la recommandee)", option.evaluation.expectedPoints - plan.evaluation.expectedPoints);
			}
	}

void WMPGPreparationPanel::DrawCompositions()
	{
	const WMPGLineupPlan& plan = *m_plan;

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	if (!ImGui::BeginTable("##Compositions", 5, flags))
		return;

	ImGui::TableSetupColumn("Formation");
	ImGui::TableSetupColumn("Points att.");
	ImGui::TableSetupColumn("V / N / D");
	ImGui::TableSetupColumn("Buts pour");
	ImGui::TableSetupColumn("Buts contre");
	ImGui::TableHeadersRow();

	for (const WMPGLineupCompositionOption& option : plan.compositions)
		{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		if (option.lineup)
			{
			const bool selected = option.composition == (m_selectedComposition.empty() ? plan.lineup.composition : m_selectedComposition);
			if (ImGui::Selectable((option.composition + " *").c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
				m_selectedComposition = option.composition;
			ImGui::SetItemTooltip("Compo detaillee dans l'onglet Compo");
			}
		else
			ImGui::TextUnformatted(option.composition.c_str());
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("%.2f", option.evaluation.expectedPoints);
		WMPGDistributionTooltip(option.evaluation.distribution, WMPGMatchNoteStyle("Matchs simules en " + option.composition));
		ImGui::TableSetColumnIndex(2);
		ImGui::Text("%.0f / %.0f / %.0f %%", option.evaluation.win * 100.0, option.evaluation.draw * 100.0, option.evaluation.loss * 100.0);
		ImGui::TableSetColumnIndex(3);
		ImGui::Text("%.2f", option.evaluation.goalsFor);
		ImGui::TableSetColumnIndex(4);
		ImGui::Text("%.2f", option.evaluation.goalsAgainst);
		}

	ImGui::EndTable();
	if (!plan.liveLineups.empty())
		{
		ImGui::Spacing();
		ImGui::TextUnformatted("En mode live (avec le bonus recommande)");
		if (ImGui::BeginTable("##LiveCompositions", 6, flags))
			{
			ImGui::TableSetupColumn("Formation");
			ImGui::TableSetupColumn("Points att.");
			ImGui::TableSetupColumn("V / N / D");
			ImGui::TableSetupColumn("Buts pour");
			ImGui::TableSetupColumn("Buts contre");
			ImGui::TableSetupColumn("Ecart avec la tactique");
			ImGui::TableHeadersRow();
			for (const WMPGLiveLineup& option : plan.liveLineups)
				{
				const WMPGLineupEvaluation& e = option.live.evaluation;
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				if (ImGui::Selectable(option.lineup.composition.c_str(), SelectedLive() == &option, ImGuiSelectableFlags_SpanAllColumns))
					m_selectedComposition = LIVE_SELECTION + option.lineup.composition;
				ImGui::SetItemTooltip("Compo detaillee dans l'onglet Compo");
				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%.2f", e.expectedPoints);
				ImGui::TableSetColumnIndex(2);
				ImGui::Text("%.0f / %.0f / %.0f %%", e.win * 100.0, e.draw * 100.0, e.loss * 100.0);
				ImGui::TableSetColumnIndex(3);
				ImGui::Text("%.2f", e.goalsFor);
				ImGui::TableSetColumnIndex(4);
				ImGui::Text("%.2f", e.goalsAgainst);
				ImGui::TableSetColumnIndex(5);
				ImGui::Text("%+.2f (marge %.2f)", option.gain, option.margin);
				}
			ImGui::EndTable();
			}
		}
	ImGui::TextDisabled("* : formations affinees (echanges de joueurs, remplacements tactiques), compo visible dans l'onglet Compo. Les autres : meilleurs joueurs, sans affinage.");
	}

void WMPGPreparationPanel::DrawForecasts(const char* id, int first, int last, bool withImpact)
	{
	const WMPGLineupPlan& plan = *m_plan;
	const WMPGMercatoDataSet& dataSet = m_state.engine.GetDataSet();

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Sortable;
	if (!ImGui::BeginTable(id, withImpact ? 9 : 8, flags))
		return;

	ImGui::TableSetupColumn("Poste");
	ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Club");
	ImGui::TableSetupColumn("Affiche");
	ImGui::TableSetupColumn("Statut");
	ImGui::TableSetupColumn("Joue");
	ImGui::TableSetupColumn("Note att.");
	ImGui::TableSetupColumn("Buts att.");
	if (withImpact) ImGui::TableSetupColumn("Impact");
	ImGui::TableHeadersRow();

	std::vector<int> order;
	for (int i = first; i < last; ++i) order.push_back(i);

	if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount > 0)
		{
		const int column = specs->Specs[0].ColumnIndex;
		const bool ascending = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
		std::stable_sort(order.begin(), order.end(), [&](int a, int b)
			{
			const WMPGLineupForecast& fa = plan.forecasts[a];
			const WMPGLineupForecast& fb = plan.forecasts[b];
			double va = 0.0, vb = 0.0;
			switch (column)
				{
				case 0: va = static_cast<double>(fa.position); vb = static_cast<double>(fb.position); break;
				case 1: return ascending ? fa.name < fb.name : fa.name > fb.name;
				case 5: va = fa.playProbability; vb = fb.playProbability; break;
				case 6: va = fa.meanRating; vb = fb.meanRating; break;
				case 7: va = fa.goalRate * fa.playProbability; vb = fb.goalRate * fb.playProbability; break;
				case 8:
					{
					const WMPGLineupPlayerImpact* ia = plan.FindImpact(fa.id);
					const WMPGLineupPlayerImpact* ib = plan.FindImpact(fb.id);
					va = ia ? ia->deltaPoints : 0.0;
					vb = ib ? ib->deltaPoints : 0.0;
					break;
					}
				default: va = fa.Score(); vb = fb.Score(); break;
				}
			return ascending ? va < vb : va > vb;
			});
		}

	for (int i : order)
		{
		const WMPGLineupForecast& forecast = plan.forecasts[i];

		ImGui::TableNextRow();
		ImGui::PushID(i);

		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(WMPGPositionShortName(forecast.position));

		ImGui::TableSetColumnIndex(1);
		const auto index = m_state.FindPlayerIndex(forecast.id);
		if (ImGui::Selectable(forecast.name.c_str(), index && m_state.selectedPlayer == index, ImGuiSelectableFlags_SpanAllColumns) && index)
			m_state.selectedPlayer = index;

		ImGui::TableSetColumnIndex(2);
		ImGui::TextUnformatted(dataSet.GetClubName(forecast.clubId).c_str());

		ImGui::TableSetColumnIndex(3);
		if (forecast.opponentClubId.empty()) ImGui::TextDisabled("ne joue pas");
		else ImGui::Text("%s %s", forecast.home ? "vs" : "@", dataSet.GetClubName(forecast.opponentClubId).c_str());

		ImGui::TableSetColumnIndex(4);
		if (forecast.availability == WMPGPlayerAvailability::Available) ImGui::TextDisabled("-");
		else ImGui::TextColored(forecast.availability == WMPGPlayerAvailability::Uncertain ? COLOR_WARNING : COLOR_BAD, "%s", WMPGAvailabilityName(forecast.availability));

		ImGui::TableSetColumnIndex(5);
		ImGui::Text("%.0f%%", forecast.playProbability * 100.0);

		ImGui::TableSetColumnIndex(6);
		ImGui::Text("%.1f", forecast.meanRating);
		{
		WMPGDistributionStyle style;
		style.title = "Notes simulees de " + forecast.name;
		style.valueLabel = "Note MPG";
		style.binWidth = 0.5;
		style.decimals = 1;
		style.missingLabel = "sans note";
		style.explanation = "Note s'il joue : forme, adversaire et score simule de son match (buts du joueur compris).";
		WMPGDistributionTooltip(forecast.ratingDistribution, style);
		}

		ImGui::TableSetColumnIndex(7);
		ImGui::Text("%.2f", forecast.goalRate * forecast.playProbability);

		if (withImpact)
			{
			ImGui::TableSetColumnIndex(8);
			DrawImpactCell(plan.FindImpact(forecast.id));
			}

		ImGui::PopID();
		}

	ImGui::EndTable();
	}

void WMPGPreparationPanel::DrawImpactCell(const WMPGLineupPlayerImpact* impact)
	{
	if (!impact) return;

	if (impact->starter)
		ImGui::TextColored(impact->deltaPoints >= 0.0 ? COLOR_GOOD : COLOR_BAD, "%+.2f", impact->deltaPoints);
	else if (impact->comparedWith.empty())
		ImGui::TextDisabled("-");
	else
		ImGui::TextColored(impact->deltaPoints > 0.0 ? COLOR_WARNING : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "%+.2f", impact->deltaPoints);

	if (ImGui::IsItemHovered() && !impact->comparedWith.empty())
		{
		if (impact->starter)
			ImGui::SetTooltip("Titulaire : le remplacer par %s ferait perdre %.2f pt(s) attendu(s).", PlayerName(impact->comparedWith).c_str(), impact->deltaPoints);
		else
			ImGui::SetTooltip("L'aligner a la place de %s : %+.2f pt(s) attendu(s).", PlayerName(impact->comparedWith).c_str(), impact->deltaPoints);
		}
	}

void WMPGPreparationPanel::DrawExplanation(const std::string& playerId)
	{
	const WMPGLineupPlan& plan = *m_plan;
	const WMPGLineupForecast* forecast = plan.FindForecast(playerId);
	const WMPGLineupPlayerImpact* impact = plan.FindImpact(playerId);
	if (!forecast || !impact) return;

	const WMPGMercatoDataSet& dataSet = m_state.engine.GetDataSet();
	const WMPGLineupForecast::Breakdown& b = forecast->breakdown;

	WMPGParameterSet& parameters = m_state.engine.GetLineupOptimizers().Selected().GetParameters();
	auto parameter = [&](const char* id, double fallback) { return parameters.Contains(id) ? parameters.Get(id) : fallback; };

	ImGui::SeparatorText(("Pourquoi " + forecast->name + " ?").c_str());

	// Verdict.
	const double noise = parameter("searchMinGain", 0.01);

	if (!impact->comparedWith.empty() && std::abs(impact->deltaPoints) < noise)
		ImGui::TextColored(COLOR_WARNING, "%s : equivalent a %s (ecart de %+.3f pt, dans le bruit de la simulation). Les deux choix se valent.",
			impact->starter ? "Titulaire" : impact->bench ? "Remplacant" : "Hors du groupe", PlayerName(impact->comparedWith).c_str(), impact->deltaPoints);
	else if (impact->starter)
		{
		if (impact->comparedWith.empty())
			ImGui::TextColored(COLOR_GOOD, "Titulaire (aucune alternative a son poste).");
		else
			ImGui::TextColored(COLOR_GOOD, "Titulaire : il rapporte %+.2f pt(s) attendu(s) par rapport a %s, la meilleure alternative a son poste.",
				impact->deltaPoints, PlayerName(impact->comparedWith).c_str());
		}
	else if (impact->comparedWith.empty())
		ImGui::TextDisabled("Non aligne : pas de titulaire a son poste dans la formation retenue.");
	else if (impact->deltaPoints > 0.005)
		ImGui::TextColored(COLOR_WARNING, "L'aligner a la place de %s rapporterait %+.2f pt(s) : ecart dans le bruit de la simulation ou alternative non testee par la recherche.",
			PlayerName(impact->comparedWith).c_str(), impact->deltaPoints);
	else
		ImGui::TextColored(COLOR_WARNING, "%s : l'aligner a la place de %s (l'echange le plus favorable) donnerait %+.2f pt(s) attendu(s).",
			impact->bench ? "Remplacant" : "Hors du groupe", PlayerName(impact->comparedWith).c_str(), impact->deltaPoints);

	// Remplacements tactiques : un remplacant designe joue souvent autant qu'un titulaire.
	for (const WMPGLineupIds::Sub& sub : plan.lineup.tacticalSubs)
		{
		if (sub.sub == playerId)
			ImGui::TextWrapped("Remplacant tactique de %s : il entre des que %s a moins de %.1f. Titulariser %s et garder %s en recours "
				"permet de profiter du meilleur des deux (le titulaire reste s'il fait un bon match, sinon il entre).",
				PlayerName(sub.starter).c_str(), PlayerName(sub.starter).c_str(), sub.threshold, PlayerName(sub.starter).c_str(), forecast->name.c_str());
		else if (sub.starter == playerId)
			ImGui::TextWrapped("Remplace par %s si sa note est inferieure a %.1f.", PlayerName(sub.sub).c_str(), sub.threshold);
		}

	// Temps de jeu.
	ImGui::Text("Probabilite d'avoir une note : %.0f%%", forecast->playProbability * 100.0);
	ImGui::Indent();
	if (!b.clubPlays)
		ImGui::TextColored(COLOR_BAD, "Son club ne joue pas cette journee.");
	else
		ImGui::TextDisabled("Affiche : %s %s", forecast->home ? "a domicile contre" : "a l'exterieur contre",
			forecast->opponentClubId.empty() ? "?" : dataSet.GetClubName(forecast->opponentClubId).c_str());

	if (b.seasonClubMatches > 0)
		ImGui::BulletText("Saison en cours : note dans %d des %d matchs ou il etait disponible (%.0f%%)", b.seasonPlayed, b.seasonClubMatches, 100.0 * b.seasonPlayed / b.seasonClubMatches);
	else
		ImGui::BulletText("Saison : aucun match ou il etait disponible");
	if (b.injuredMatches + b.suspendedMatches > 0)
		ImGui::BulletText("Non comptes : %d match(s) manque(s) sur blessure, %d sur suspension", b.injuredMatches, b.suspendedMatches);
	if (!b.detailed)
		ImGui::TextDisabled("    (detail match par match indisponible : absences des derniers matchs et statuts MPG publies)");
	if (b.previousClubMatches > 0)
		ImGui::BulletText("Saison precedente (dans la fenetre) : %d / %d (%.0f%%)", b.previousPlayed, b.previousClubMatches, 100.0 * b.previousPlayed / b.previousClubMatches);
	if (b.previousUnavailable > 0)
		ImGui::TextDisabled("    (%d match(s) manque(s) sur blessure ou suspension retire(s) des matchs du club)", b.previousUnavailable);
	if (b.seasonPlayRate >= 0.0)
		ImGui::BulletText("=> taux sur les %.0f dernieres journees, les plus recentes comptant plus : %.0f%%", parameter("historyWindow", 30.0), b.seasonPlayRate * 100.0);
	if (b.recentCount > 0)
		ImGui::BulletText("Derniers matchs : %d / %d joues (poids %.0f%%)", b.recentPlayed, b.recentCount, parameter("recentPlayWeight", 0.4) * 100.0);
	if (b.statusFactor <= 0.0)
		ImGui::BulletText("Statut MPG : %s => ne jouera pas", WMPGAvailabilityName(forecast->availability));
	else if (b.statusFactor < 1.0)
		ImGui::BulletText("Statut MPG : %s => x%.2f", WMPGAvailabilityName(forecast->availability), b.statusFactor);
	else
		ImGui::BulletText("Statut MPG : disponible");
	if (b.trailingAbsences > 0 && b.statusFactor > 0.0)
		ImGui::TextColored(COLOR_WARNING, "    Revient de %s : a manque les %d dernier(s) match(s). MPG ne le signale plus pour cette journee, il est donc considere disponible (a surveiller).",
			b.trailingAbsenceStatus == 5 ? "suspension" : "blessure", b.trailingAbsences);
	ImGui::Unindent();

	// Note.
	ImGui::Text("Note attendue s'il joue : %.2f (ecart-type %.2f), buts attendus s'il joue : %.2f", forecast->meanRating, forecast->ratingDeviation, forecast->goalRate);
	ImGui::Indent();
	ImGui::BulletText("Moyenne ponderee : %.2f (equivalent a %.0f match(s) recent(s), lissee vers %.1f)", b.seasonRating, b.ratingSample, parameter("defaultRating", 5.0));
	if (forecast->position != WMPGPlayerPosition::Goalkeeper)
		ImGui::BulletText("Buts (ponderes) : %.1f en %.0f match(s) joue(s), lisses vers la moyenne du poste", b.goalsObserved, b.goalSample);
	if (b.recentRating >= 0.0)
		ImGui::BulletText("Forme recente : %.2f (poids %.0f%%)", b.recentRating, parameter("recentRatingWeight", 0.3) * 100.0);
	if (forecast->fixture >= 0)
		{
		const std::string club = dataSet.GetClubName(forecast->clubId);
		ImGui::BulletText("Score attendu : %s %.1f - %.1f %s (d'habitude %s marque %.1f et encaisse %.1f par match)",
			club.c_str(), forecast->expectedGoalsFor, forecast->expectedGoalsAgainst, dataSet.GetClubName(forecast->opponentClubId).c_str(),
			club.c_str(), forecast->clubGoalsFor, forecast->clubGoalsAgainst);
		ImGui::BulletText("=> effet du score : %+.2f (%.2f par but encaisse, %.2f par but marque)", b.opponentAdjustment, forecast->concededSensitivity, forecast->scoredSensitivity);
		}
	if (std::abs(b.homeAdjustment) > 1e-9)
		ImGui::BulletText("%s : %+.2f", forecast->home ? "Domicile" : "Exterieur", b.homeAdjustment);
	ImGui::Unindent();

	ImGui::TextDisabled("Un titulaire absent est remplace par le banc : un joueur fort mais incertain peut donc rester interessant, la simulation en tient compte.");
	}
