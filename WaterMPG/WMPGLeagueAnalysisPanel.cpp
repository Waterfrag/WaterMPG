#include "WMPGLeagueAnalysisPanel.h"

#include "WMPGAppState.h"
#include "WMPGDistributionView.h"
#include "WMPGLineupOptimizer.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <map>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
	{
	const ImVec4 COLOR_MINE(0.45f, 0.75f, 1.0f, 1.0f);

	// Poste (G, D, M, A) du slot-ieme titulaire d'une formation ("343" : 1 G, 3 D, 4 M, 3 A).
	int SlotLine(int slot, const std::string& composition)
		{
		WMPGComposition counts;
		if (!WMPGParseComposition(composition, counts)) return -1;
		int index = 0;
		for (int line = 0; line < 4; ++line)
			for (int i = 0; i < counts[line]; ++i, ++index)
				if (index == slot) return line;
		return -1;
		}

	// Fond de cellule proportionnel a une probabilite.
	void ShadeCell(double share, ImVec4 color = ImVec4(0.25f, 0.55f, 0.95f, 1.0f))
		{
		if (share <= 0.0) return;
		color.w = static_cast<float>(std::min(0.85, 0.08 + 0.9 * share));
		ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(color));
		}

	void Percent(double share)
		{
		if (share <= 0.0) ImGui::TextDisabled("-");
		else if (share < 0.005) ImGui::TextUnformatted("<1%");
		else ImGui::Text("%.0f%%", 100.0 * share);
		}

	// Infobulle de l'element precedent : distribution du rang final d'un coach sur les saisons simulees.
	void RankTooltip(const WMPGLeagueAnalysis::Team& team, int draws)
		{
		if (!ImGui::IsItemHovered()) return;
		std::vector<float> ranks;
		for (std::size_t rank = 0; rank < team.rankShare.size(); ++rank)
			ranks.insert(ranks.end(), static_cast<std::size_t>(std::llround(team.rankShare[rank] * draws)), static_cast<float>(rank + 1));
		WMPGDistribution distribution;
		distribution.Set(std::move(ranks));

		WMPGDistributionStyle style;
		style.title = team.name + " : rang final";
		style.valueLabel = "Rang a la fin de la saison reguliere";
		style.explanation = "Egalites departagees au hasard.";
		style.binWidth = 1.0;
		style.range = std::pair(1.0, static_cast<double>(team.rankShare.size()));
		style.reversed = true;     // Le 1er a droite.
		style.decimals = 1;
		WMPGDistributionTooltip(distribution, style);
		}
	}

WMPGLeagueAnalysisPanel::WMPGLeagueAnalysisPanel(WMPGAppState& state)
	: Water::WUIPanel("LeagueAnalysisPanel", "Analyse de ligue", true),
	m_state(state)
	{
	}

WMPGLeagueAnalysisPanel::~WMPGLeagueAnalysisPanel()
	{
	CancelComputation();
	}

void WMPGLeagueAnalysisPanel::StartComputation(bool newPlayoffPlan)
	{
	CancelComputation();
	const WMPGMercatoEngine& engine = m_state.engine;
	if (!engine.HasData() || !engine.GetDataSet().matchDay)
		return;

	// Copie : le calcul ne depend pas des donnees affichees (rechargement possible). Comme pour la
	// preparation, les parametres de l'optimiseur sont relus par le thread sans synchronisation.
	auto dataSet = std::make_shared<WMPGMercatoDataSet>(engine.GetDataSet());
	auto cancel = std::make_shared<std::atomic<bool>>(false);
	auto progress = std::make_shared<std::atomic<int>>(0);
	auto progressTotal = std::make_shared<std::atomic<int>>(0);
	const WMPGLineupOptimizer* optimizer = &m_state.engine.GetLineupOptimizers().Selected();
	const int draws = m_draws;
	const bool strength = m_strength;
	const auto playoffPlan = newPlayoffPlan ? std::nullopt : m_state.GetPlayoffBonuses();
	std::optional<std::map<WMPGBonus, int>> choice;
	if (const auto* keep = m_state.GetPlayoffChoice()) choice = *keep;
	m_choiceVersion = m_state.playoffChoiceVersion;

	m_cancel = cancel;
	m_progress = progress;
	m_progressTotal = progressTotal;
	m_future = std::async(std::launch::async, [dataSet, cancel, progress, progressTotal, optimizer, draws, strength, playoffPlan, choice]()
		{
		WMPGLeagueAnalysisInput input{ *dataSet, *dataSet->matchDay, cancel.get() };
		input.draws = draws;
		input.strength = strength;
		input.progress = progress.get();
		if (playoffPlan) input.playoffPlan = &*playoffPlan;
		input.playoffChoice = choice ? &*choice : nullptr;
		input.progressTotal = progressTotal.get();
		try { return optimizer->AnalyzeLeague(input); }
		catch (const std::exception& exception)
			{
			WMPGLeagueAnalysis failed;
			failed.messages.push_back(std::string("Erreur : ") + exception.what());
			return failed;
			}
		});
	}

// Bloquant : attend que le thread ait vu la demande d'arret.
void WMPGLeagueAnalysisPanel::CancelComputation()
	{
	if (m_cancel) m_cancel->store(true);
	if (m_future.valid()) m_future.wait();
	m_future = {};
	m_cancel.reset();
	}

void WMPGLeagueAnalysisPanel::PollComputation()
	{
	if (!m_future.valid() || m_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;
	WMPGLeagueAnalysis analysis = m_future.get();
	const bool cancelled = m_cancel && m_cancel->load();
	m_cancel.reset();
	if (cancelled) return;
	if (analysis.valid)
		{
		m_state.SetPlayoffBonuses(analysis.playoffPlan, m_generation);
		m_resultsGameweek = analysis.firstSimulatedGameweek <= analysis.regularGameweeks ? analysis.firstSimulatedGameweek : analysis.regularGameweeks;
		m_lineupsGameweek = analysis.lineups.empty() ? 0 : analysis.lineups.front().gameweek;
		}
	m_analysis = std::move(analysis);
	}

std::string WMPGLeagueAnalysisPanel::PlayerName(const std::string& id) const
	{
	if (id.empty()) return "-";
	const WMPGPlayerProfile* player = m_state.engine.GetDataSet().FindPlayer(id);
	return player ? player->GetDisplayName() : id;
	}

void WMPGLeagueAnalysisPanel::DrawContent()
	{
	PollComputation();

	const WMPGMercatoEngine& engine = m_state.engine;
	if (!engine.HasData())
		{
		ImGui::TextDisabled("Aucune donnee chargee.");
		return;
		}
	const auto& matchDay = engine.GetDataSet().matchDay;
	if (!matchDay || matchDay->tournament || matchDay->schedule.empty())
		{
		ImGui::TextDisabled("Analyse de ligue indisponible : charger une ligue dont la saison a commence (calendrier MPG connu).");
		return;
		}
	const WMPGMatchDay& day = *matchDay;

	// Nouveau chargement ou correction manuelle : nouveau calcul (a la premiere ouverture de la fenetre).
	if (m_generation != m_state.inputGeneration)
		{
		m_generation = m_state.inputGeneration;
		m_analysis.reset();
		StartComputation();
		}
	else if (m_choiceVersion != m_state.playoffChoiceVersion)
		{
		m_analysis.reset();
		StartComputation();
		}

	DrawControls(day);
	if (!m_analysis) return;
	if (!m_analysis->valid)
		{
		for (const std::string& message : m_analysis->messages) ImGui::TextWrapped("%s", message.c_str());
		return;
		}

	if (ImGui::BeginTabBar("##LeagueAnalysisTabs"))
		{
		if (ImGui::BeginTabItem("Classement")) { DrawStandings(day); ImGui::EndTabItem(); }
		if (ImGui::BeginTabItem("Journees")) { DrawGameweeks(day); ImGui::EndTabItem(); }
		if (ImGui::BeginTabItem("Compos")) { DrawLineups(day); ImGui::EndTabItem(); }
		if (ImGui::BeginTabItem("Hypotheses"))
			{
			for (const std::string& message : m_analysis->messages) ImGui::BulletText("%s", message.c_str());
			ImGui::EndTabItem();
			}
		ImGui::EndTabBar();
		}
	}

void WMPGLeagueAnalysisPanel::DrawControls(const WMPGMatchDay& day)
	{
	const bool running = m_future.valid();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
	ImGui::InputInt("Saisons simulees", &m_draws, 500, 2000);
	m_draws = std::clamp(m_draws, 100, 50000);
	ImGui::SameLine();
	ImGui::Checkbox("Force (tous contre tous)", &m_strength);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Points par match de chaque coach contre chacun des autres, a domicile et a l'exterieur, sans bonus.\nIndependant du calendrier ; allonge le calcul.");
	ImGui::SameLine();
	if (running)
		{
		if (ImGui::Button("Annuler")) CancelComputation();
		ImGui::SameLine();
		const int done = m_progress ? m_progress->load() : 0;
		const int total = m_progressTotal ? m_progressTotal->load() : 0;
		if (total > 0)
			{
			ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
			ImGui::ProgressBar(static_cast<float>(done) / total, ImVec2(ImGui::GetFontSize() * 12.0f, 0.0f), (std::to_string(done) + " / " + std::to_string(total)).c_str());
			ImGui::SameLine();
			}
		ImGui::TextDisabled("Preparation de match de chaque coach pour chaque journee, puis simulation des saisons");
		(void)day;
		}
	else
		{
		if (ImGui::Button("Calculer")) { m_analysis.reset(); StartComputation(true); }
		if (m_analysis && m_analysis->valid)
			{
			ImGui::SameLine();
			ImGui::TextDisabled("%d saisons, journees %d a %d simulees, %.1f s", m_analysis->draws, m_analysis->firstSimulatedGameweek,
				m_analysis->totalGameweeks, m_analysis->seconds);
			}
		}
	ImGui::Separator();
	}

void WMPGLeagueAnalysisPanel::DrawStandings(const WMPGMatchDay& day)
	{
	const WMPGLeagueAnalysis& analysis = *m_analysis;
	const int teamCount = static_cast<int>(analysis.teams.size());
	const bool playoffs = analysis.playoffRounds > 0;
	if (analysis.playoffPlan.valid)
		{
		ImGui::TextWrapped("%s", WMPGPlayoffBonusSummary(analysis.playoffPlan).c_str());
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", WMPGPlayoffBonusDetails(analysis.playoffPlan).c_str());
		}
	const int fixed = 10 + (playoffs ? 2 : 0);
	constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit
		| ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
	// Un identifiant par format de ligue : ImGui conserve l'ordre des colonnes d'un tableau, et le melange quand elles changent.
	const std::string tableId = "##Standings" + std::to_string(teamCount) + (playoffs ? "Playoffs" : "");
	if (!ImGui::BeginTable(tableId.c_str(), fixed + teamCount, flags)) return;
	ImGui::TableSetupScrollFreeze(2, 1);
	ImGui::TableSetupColumn("#");
	ImGui::TableSetupColumn("Coach");
	ImGui::TableSetupColumn("Pts");
	ImGui::TableSetupColumn("J");
	ImGui::TableSetupColumn("V-N-D");
	ImGui::TableSetupColumn("Diff");
	ImGui::TableSetupColumn("Force");
	ImGui::TableSetupColumn("Calendrier");
	ImGui::TableSetupColumn("Pts finaux");
	ImGui::TableSetupColumn("Rang moyen");
	if (playoffs)
		{
		ImGui::TableSetupColumn("Playoffs");
		ImGui::TableSetupColumn("Champion");
		}
	for (int rank = 1; rank <= teamCount; ++rank)
		ImGui::TableSetupColumn((std::to_string(rank) + (rank == 1 ? "er" : "e")).c_str());
	// En-tetes, avec infobulles.
	const std::map<int, const char*> tips =
		{
			{ 6, "Points par match attendus contre chacun des autres coachs (domicile et exterieur, sans bonus),\nsur les journees restantes : la force de l'effectif, independante du calendrier." },
			{ 7, "Points par match attendus sur ses matchs restants (adversaires reels, bonus compris)." },
			{ 8, "Points attendus a la fin de la saison reguliere." },
			{ 9, "Rang moyen a la fin de la saison reguliere.\nSurvoler une valeur : distribution du rang sur les saisons simulees." },
		};
	ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
	for (int column = 0; column < fixed + teamCount; ++column)
		{
		ImGui::TableSetColumnIndex(column);
		ImGui::TableHeader(ImGui::TableGetColumnName(column));
		if (const auto it = tips.find(column); it != tips.end() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", it->second);
		else if (column >= fixed && ImGui::IsItemHovered()) ImGui::SetTooltip("Chance de finir a ce rang (egalites departagees au hasard).");
		}

	int position = 0;
	for (const WMPGLeagueAnalysis::Team& team : analysis.teams)
		{
		const bool mine = team.id == day.myTeamId;
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0); ImGui::Text("%d", ++position);
		ImGui::TableSetColumnIndex(1);
		if (mine) ImGui::TextColored(COLOR_MINE, "%s", team.name.c_str());
		else ImGui::TextUnformatted(team.name.c_str());
		ImGui::TableSetColumnIndex(2); ImGui::Text("%d", team.points);
		ImGui::TableSetColumnIndex(3); ImGui::Text("%d", team.played);
		ImGui::TableSetColumnIndex(4); ImGui::Text("%d-%d-%d", team.wins, team.draws, team.losses);
		ImGui::TableSetColumnIndex(5); ImGui::Text("%+d", team.goalsFor - team.goalsAgainst);
		ImGui::TableSetColumnIndex(6);
		if (team.strengthPoints > 0.0)
			{
			ImGui::Text("%.2f", team.strengthPoints);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Buts par match : %.2f marques, %.2f encaisses", team.strengthGoalsFor, team.strengthGoalsAgainst);
			}
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(7);
		if (team.remainingMatches > 0) ImGui::Text("%.2f (%d m.)", team.schedulePoints, team.remainingMatches);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(8); ImGui::Text("%.1f", team.expectedPoints);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Difference de buts attendue : %+.1f", team.expectedDifference);
		ImGui::TableSetColumnIndex(9); ImGui::Text("%.1f", team.expectedRank);
		RankTooltip(team, analysis.draws);
		int column = 10;
		if (playoffs)
			{
			ImGui::TableSetColumnIndex(column++); ShadeCell(team.playoffs, ImVec4(0.3f, 0.8f, 0.4f, 1.0f)); Percent(team.playoffs);
			ImGui::TableSetColumnIndex(column++); ShadeCell(team.champion, ImVec4(0.95f, 0.75f, 0.2f, 1.0f)); Percent(team.champion);
			}
		for (int rank = 0; rank < teamCount; ++rank)
			{
			ImGui::TableSetColumnIndex(column + rank);
			ShadeCell(team.rankShare[rank]);
			Percent(team.rankShare[rank]);
			}
		}
	ImGui::EndTable();
	}

bool WMPGLeagueAnalysisPanel::GameweekCombo(const char* id, int& gameweek, bool simulatedOnly) const
	{
	const WMPGLeagueAnalysis& analysis = *m_analysis;
	std::set<int> weeks;
	if (simulatedOnly) for (const auto& lineup : analysis.lineups) weeks.insert(lineup.gameweek);
	else for (const auto& fixture : analysis.fixtures) weeks.insert(fixture.gameweek);
	if (weeks.empty()) return false;
	if (!weeks.count(gameweek)) gameweek = *weeks.begin();

	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
	const std::string label = "J" + std::to_string(gameweek);
	if (ImGui::BeginCombo(id, label.c_str()))
		{
		for (const int week : weeks)
			{
			const bool played = week < analysis.firstSimulatedGameweek;
			const std::string item = "J" + std::to_string(week) + (played ? " (jouee)" : "");
			if (ImGui::Selectable(item.c_str(), week == gameweek)) gameweek = week;
			}
		ImGui::EndCombo();
		}
	ImGui::SameLine();
	if (ImGui::ArrowButton((std::string(id) + "Prev").c_str(), ImGuiDir_Left))
		{
		auto it = weeks.find(gameweek);
		if (it != weeks.begin()) gameweek = *std::prev(it);
		}
	ImGui::SameLine();
	if (ImGui::ArrowButton((std::string(id) + "Next").c_str(), ImGuiDir_Right))
		{
		auto it = weeks.find(gameweek);
		if (std::next(it) != weeks.end()) gameweek = *std::next(it);
		}
	return true;
	}

void WMPGLeagueAnalysisPanel::DrawGameweeks(const WMPGMatchDay& day)
	{
	const WMPGLeagueAnalysis& analysis = *m_analysis;
	if (!GameweekCombo("Journee##Results", m_resultsGameweek, false)) return;

	constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
	if (!ImGui::BeginTable("##Results", 7, flags)) return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Domicile");
	ImGui::TableSetupColumn("Exterieur");
	ImGui::TableSetupColumn("Buts attendus");
	ImGui::TableSetupColumn("1");
	ImGui::TableSetupColumn("N");
	ImGui::TableSetupColumn("2");
	ImGui::TableSetupColumn("Score reel");
	ImGui::TableHeadersRow();
	auto name = [&](const std::string& id)
		{
		if (id == day.myTeamId) ImGui::TextColored(COLOR_MINE, "%s", day.TeamName(id).c_str());
		else ImGui::TextUnformatted(day.TeamName(id).c_str());
		};
	for (const WMPGLeagueAnalysis::Fixture& fixture : analysis.fixtures)
		{
		if (fixture.gameweek != m_resultsGameweek) continue;
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0); name(fixture.home);
		ImGui::TableSetColumnIndex(1); name(fixture.away);
		if (fixture.played)
			{
			for (int c = 2; c <= 5; ++c) { ImGui::TableSetColumnIndex(c); ImGui::TextDisabled("-"); }
			ImGui::TableSetColumnIndex(6); ImGui::Text("%d - %d", fixture.homeScore, fixture.awayScore);
			continue;
			}
		const bool simulated = fixture.homeWin + fixture.draw + fixture.awayWin > 0.0;
		// Le score exact le plus frequent est presque toujours petit et rare : en infobulle, pour ne pas passer pour la prevision.
		ImGui::TableSetColumnIndex(2);
		if (simulated)
			{
			ImGui::Text("%.2f - %.2f", fixture.homeGoals, fixture.awayGoals);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Moyenne des buts simules, buts MPG compris.\nScore exact le plus frequent : %d - %d (%.0f%% des simulations).",
					fixture.likelyHome, fixture.likelyAway, 100.0 * fixture.likelyShare);
			}
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(3); ShadeCell(fixture.homeWin); Percent(fixture.homeWin);
		ImGui::TableSetColumnIndex(4); ShadeCell(fixture.draw, ImVec4(0.6f, 0.6f, 0.6f, 1.0f)); Percent(fixture.draw);
		ImGui::TableSetColumnIndex(5); ShadeCell(fixture.awayWin); Percent(fixture.awayWin);
		ImGui::TableSetColumnIndex(6); ImGui::TextDisabled("a jouer");
		}
	ImGui::EndTable();
	}

void WMPGLeagueAnalysisPanel::DrawLineups(const WMPGMatchDay& day)
	{
	const WMPGLeagueAnalysis& analysis = *m_analysis;
	if (!GameweekCombo("Journee##Lineups", m_lineupsGameweek, true))
		{
		ImGui::TextDisabled("Aucune journee de saison reguliere a simuler.");
		return;
		}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
	if (ImGui::BeginCombo("Coach##Lineups", m_lineupsTeam.empty() ? "Tous" : day.TeamName(m_lineupsTeam).c_str()))
		{
		if (ImGui::Selectable("Tous", m_lineupsTeam.empty())) m_lineupsTeam.clear();
		for (const auto& team : analysis.teams)
			if (ImGui::Selectable(team.name.c_str(), team.id == m_lineupsTeam)) m_lineupsTeam = team.id;
		ImGui::EndCombo();
		}

	// Adversaire de chaque coach a cette journee.
	std::map<std::string, std::pair<std::string, bool>> opponents;
	for (const auto& fixture : analysis.fixtures)
		if (fixture.gameweek == m_lineupsGameweek)
			{
			opponents[fixture.home] = { fixture.away, true };
			opponents[fixture.away] = { fixture.home, false };
			}

	ImGui::BeginChild("##LineupsList");
	for (const auto& team : analysis.teams)
		{
		if (!m_lineupsTeam.empty() && team.id != m_lineupsTeam) continue;
		const WMPGLeagueAnalysis::Lineup* lineup = nullptr;
		for (const auto& candidate : analysis.lineups)
			if (candidate.gameweek == m_lineupsGameweek && candidate.teamId == team.id) { lineup = &candidate; break; }
		if (!lineup) continue;

		const auto& ids = lineup->lineup;
		std::string title = team.name + " - " + ids.composition + (lineup->optimized ? " (optimisee)" : " (estimee)");
		if (const auto it = opponents.find(team.id); it != opponents.end())
			title += (it->second.second ? " - recoit " : " - chez ") + day.TeamName(it->second.first);
		char rating[48];
		std::snprintf(rating, sizeof(rating), " - notes attendues %.1f", lineup->expectedRating);
		title += rating;
		if (team.id == day.myTeamId) ImGui::PushStyleColor(ImGuiCol_Text, COLOR_MINE);
		const bool open = ImGui::CollapsingHeader((title + "###Lineup" + team.id).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
		if (team.id == day.myTeamId) ImGui::PopStyleColor();
		if (!open) continue;

		// Une ligne par poste.
		std::array<std::string, 4> lines;
		for (std::size_t slot = 0; slot < ids.starters.size(); ++slot)
			{
			const int line = SlotLine(static_cast<int>(slot), ids.composition);
			if (line < 0) continue;
			std::string name = ids.starters[slot].empty() ? "(Rotaldo)" : PlayerName(ids.starters[slot]);
			if (!ids.captain.empty() && ids.starters[slot] == ids.captain) name += " (C)";
			lines[line] += (lines[line].empty() ? "" : ", ") + name;
			}
		static const char* names[4] = { "G", "D", "M", "A" };
		ImGui::Indent();
		for (int line = 0; line < 4; ++line)
			ImGui::Text("%s  %s", names[line], lines[line].c_str());
		std::string bench;
		for (const std::string& id : ids.bench) bench += (bench.empty() ? "" : ", ") + PlayerName(id);
		ImGui::TextDisabled("Banc : %s", bench.empty() ? "-" : bench.c_str());
		if (ids.bonus != WMPGBonus::None)
			ImGui::Text("Bonus : %s%s", WMPGBonusName(ids.bonus), ids.bonusTarget.empty() ? "" : (" sur " + PlayerName(ids.bonusTarget)).c_str());
		else if (lineup->optimized)
			ImGui::TextDisabled("Bonus : aucun");
		for (const auto& sub : ids.tacticalSubs)
			ImGui::TextDisabled("Remplacement : %s pour %s sous %.1f", PlayerName(sub.sub).c_str(), PlayerName(sub.starter).c_str(), sub.threshold);
		ImGui::Unindent();
		}
	ImGui::EndChild();
	}
