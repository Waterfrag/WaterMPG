#include "WMPGPostMortemPanels.h"

#include "WMPGAppState.h"
#include "WMPGCache.h"
#include "WMPGMatchView.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
	{
	const ImVec4 COLOR_GOOD(0.4f, 0.9f, 0.4f, 1.0f);
	const ImVec4 COLOR_WARNING(1.0f, 0.6f, 0.3f, 1.0f);
	const ImVec4 COLOR_BAD(1.0f, 0.4f, 0.4f, 1.0f);

	ImVec4 PointsColor(double points)
		{
		if (points >= 2.0) return COLOR_GOOD;
		if (points >= 1.0) return COLOR_WARNING;
		return COLOR_BAD;
		}

	// Meme ordre que l'optimiseur : differentiel, moyenne d'equipe, buts marques.
	bool Better(const WMPGPostMortemScore& a, const WMPGPostMortemScore& b)
		{
		const int diffA = a.goalsFor - a.goalsAgainst;
		const int diffB = b.goalsFor - b.goalsAgainst;
		if (diffA != diffB) return diffA > diffB;
		if (std::abs(a.average - b.average) > 1e-9) return a.average > b.average;
		return a.goalsFor > b.goalsFor;
		}

	int BestOptimal(const WMPGPostMortemAnalysis& analysis)
		{
		int best = -1;
		for (std::size_t i = 0; i < analysis.optimal.size(); ++i)
			if (best < 0 || Better(analysis.optimal[i].score, analysis.optimal[static_cast<std::size_t>(best)].score))
				best = static_cast<int>(i);
		return best;
		}

	const WMPGPostMortemLineup* SelectedLineup(const WMPGPostMortemAnalysis& analysis, int index)
		{
		if (index < 0 || index >= static_cast<int>(analysis.optimal.size())) return &analysis.real;
		return &analysis.optimal[static_cast<std::size_t>(index)];
		}

	std::string LineupLabel(const WMPGPostMortemLineup& lineup)
		{
		return lineup.real ? "Compo reelle (" + lineup.composition + ")" : "Optimale " + lineup.composition;
		}

	// Titulaires par ligne ; (C) capitaine, (+1) cible du McDo+.
	std::string StartersText(const WMPGPostMortemLineup& lineup)
		{
		const WMPGTeamSheet& sheet = lineup.home ? lineup.match.home : lineup.match.away;
		WMPGComposition counts;
		if (!WMPGParseComposition(sheet.composition, counts)) counts = { 1, 3, 4, 3 };

		std::string text;
		std::size_t slot = 0;
		for (std::size_t line = 0; line < counts.size(); ++line)
			{
			if (line > 0) text += "  |  ";
			for (int k = 0; k < counts[line] && slot < sheet.starters.size(); ++k, ++slot)
				{
				if (k > 0) text += ", ";
				const int index = sheet.starters[slot];
				if (index < 0 || index >= static_cast<int>(lineup.match.players.size())) { text += "Rotaldo"; continue; }
				text += lineup.match.players[static_cast<std::size_t>(index)].name;
				if (index == sheet.captain) text += " (C)";
				if (sheet.bonus == WMPGBonus::BoostOnePlayer && index == sheet.bonusTarget) text += " (+1)";
				}
			}
		return text;
		}

	// Cumul de scores (moyenne de chaque journee, puis moyenne des journees).
	struct Totals
		{
		int gameweeks = 0;
		double points = 0.0;
		double wins = 0.0;
		double draws = 0.0;
		double losses = 0.0;
		double goalsFor = 0.0;
		double goalsAgainst = 0.0;
		double average = 0.0;

		void Add(const std::vector<const WMPGPostMortemScore*>& scores)
			{
			if (scores.empty()) return;
			const double weight = 1.0 / static_cast<double>(scores.size());
			for (const WMPGPostMortemScore* score : scores)
				{
				points += weight * score->points;
				wins += weight * (score->points == 3);
				draws += weight * (score->points == 1);
				losses += weight * (score->points == 0);
				goalsFor += weight * score->goalsFor;
				goalsAgainst += weight * score->goalsAgainst;
				average += weight * score->average;
				}
			gameweeks++;
			}

		double PerMatch(double value) const { return gameweeks > 0 ? value / gameweeks : 0.0; }
		};

	std::vector<const WMPGPostMortemScore*> Scores(const WMPGPostMortemLineup& lineup, bool all)
		{
		std::vector<const WMPGPostMortemScore*> scores;
		if (!all) { scores.push_back(&lineup.score); return scores; }
		for (const auto& [team, score] : lineup.versus) scores.push_back(&score);
		return scores;
		}

	void DrawTeams(const WMPGPostMortemLineup& lineup, const WMPGPostMortemData& data, WMPGAppState& app)
		{
		const WMPGMatch& match = lineup.match;
		const std::string home = data.TeamName(match.home.teamId);
		const std::string away = data.TeamName(match.away.teamId);

		if (ImGui::GetContentRegionAvail().x > 1100.0f && ImGui::BeginTable("##PostMortemTeams", 2, ImGuiTableFlags_SizingStretchSame))
			{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			WMPGDrawMatchTeam("##PMHome", lineup.result.home, match.home, match, home, app);
			ImGui::TableSetColumnIndex(1);
			WMPGDrawMatchTeam("##PMAway", lineup.result.away, match.away, match, away, app);
			ImGui::EndTable();
			}
		else
			{
			WMPGDrawMatchTeam("##PMHome", lineup.result.home, match.home, match, home, app);
			ImGui::Spacing();
			WMPGDrawMatchTeam("##PMAway", lineup.result.away, match.away, match, away, app);
			}

		if (ImGui::CollapsingHeader("Deroulement", ImGuiTreeNodeFlags_DefaultOpen))
			{
			for (const std::string& event : lineup.result.home.events) ImGui::BulletText("[%s] %s", home.c_str(), event.c_str());
			for (const std::string& event : lineup.result.away.events) ImGui::BulletText("[%s] %s", away.c_str(), event.c_str());
			}
		}

	// Journee selectionnee et son analyse ; affiche un message et renvoie nullptr sinon.
	const WMPGPostMortemAnalysis* SelectedAnalysis(const WMPGPostMortemState& state)
		{
		const WMPGPostMortemData* data = state.GetData();
		if (!data)
			{
			ImGui::TextDisabled(state.IsLoading() ? "Chargement..." : "Aucune ligue chargee (fenetre Post mortem).");
			return nullptr;
			}

		const auto& analyses = state.GetAnalyses();
		if (state.selectedGameweek < 0 || state.selectedGameweek >= static_cast<int>(analyses.size()))
			{
			ImGui::TextDisabled("Selectionne une journee dans la fenetre Post mortem.");
			return nullptr;
			}

		const auto& analysis = analyses[static_cast<std::size_t>(state.selectedGameweek)];
		if (!analysis)
			{
			ImGui::TextDisabled(state.IsAnalysing() ? "Analyse de la journee en cours..." : "Pas de match termine pour cette equipe sur cette journee.");
			return nullptr;
			}
		return &*analysis;
		}
	}

// --- Etat partage ------------------------------------------------------------------------

WMPGPostMortemState::WMPGPostMortemState(WMPGAppState& appState)
	: app(appState)
	{
	}

WMPGPostMortemState::~WMPGPostMortemState()
	{
	CancelLoad();
	StopAnalysis();
	}

void WMPGPostMortemState::Load(const WMPGPostMortemSource& source)
	{
	CancelLoad();
	StopAnalysis();

	m_source = source;
	m_error.clear();

	auto job = std::make_shared<LoadJob>();
	m_loadJob = job;

	const WMPGClient& client = app.client;
	const WMPGCache cache(WMPGGetDataDirectory() / "cache");

	m_loadFuture = std::async(std::launch::async, [&client, cache, source, job]()
		{
		auto progress = [job](const std::string& step, float value)
			{
			std::lock_guard lock(job->mutex);
			job->step = step;
			job->progress = value;
			};
		return WMPGLoadPostMortem(client, cache, source, progress, job->cancel);
		});
	}

void WMPGPostMortemState::GetLoadProgress(std::string& step, float& progress) const
	{
	step.clear();
	progress = 0.0f;
	if (!m_loadJob) return;

	std::lock_guard lock(m_loadJob->mutex);
	step = m_loadJob->step;
	progress = m_loadJob->progress;
	}

void WMPGPostMortemState::CancelLoad()
	{
	if (!m_loadFuture.valid()) return;

	m_loadJob->cancel = true;
	try { m_loadFuture.get(); }
	catch (...) {}
	m_loadJob.reset();
	}

void WMPGPostMortemState::Update()
	{
	if (m_loadFuture.valid() && m_loadFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
		try
			{
			WMPGPostMortemData data = m_loadFuture.get();
			m_data = std::make_shared<const WMPGPostMortemData>(std::move(data));
			selectedGameweek = m_data->gameweeks.empty() ? -1 : static_cast<int>(m_data->gameweeks.size()) - 1;
			selectedLineup = -1;
			StartAnalysis();
			}
		catch (const std::exception& exception)
			{
			m_error = exception.what();
			}
		m_loadJob.reset();
		}

	if (m_analysisFuture.valid() && m_analysisFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
		try { m_analysisFuture.get(); }
		catch (const std::exception& exception) { m_error = std::string("Analyse : ") + exception.what(); }
		}

	if (m_analysisJob)
		{
		std::lock_guard lock(m_analysisJob->mutex);
		for (auto& [index, analysis] : m_analysisJob->done)
			if (index < m_analyses.size())
				{
				m_analyses[index] = std::move(analysis);
				m_analysedCount++;
				}
		m_analysisJob->done.clear();
		}
	}

void WMPGPostMortemState::SetOptions(const WMPGPostMortemOptions& options)
	{
	if (options == m_options) return;
	m_options = options;
	StartAnalysis();
	}

void WMPGPostMortemState::StartAnalysis()
	{
	StopAnalysis();
	if (!m_data) return;

	m_analyses.assign(m_data->gameweeks.size(), std::nullopt);
	m_analysedCount = 0;

	auto job = std::make_shared<AnalysisJob>();
	m_analysisJob = job;

	const std::shared_ptr<const WMPGPostMortemData> data = m_data;
	const WMPGPostMortemOptions options = m_options;

	// Journees les plus recentes d'abord (la derniere est selectionnee).
	m_analysisFuture = std::async(std::launch::async, [job, data, options]()
		{
		const WMPGMatchEngine engine;
		for (std::size_t i = data->gameweeks.size(); i-- > 0;)
			{
			if (job->cancel) return;
			std::optional<WMPGPostMortemAnalysis> analysis = WMPGAnalysePostMortem(*data, data->gameweeks[i], engine, options, &job->cancel);
			if (job->cancel) return;

			std::lock_guard lock(job->mutex);
			job->done.emplace_back(i, std::move(analysis));
			}
		});
	}

void WMPGPostMortemState::StopAnalysis()
	{
	if (m_analysisFuture.valid())
		{
		m_analysisJob->cancel = true;
		try { m_analysisFuture.get(); }
		catch (...) {}
		}
	m_analysisJob.reset();
	}

// --- Post mortem : source et journees ----------------------------------------------------

WMPGPostMortemPanel::WMPGPostMortemPanel(WMPGPostMortemState& state)
	: Water::WUIPanel("PostMortem", "Post mortem", true),
	m_state(state)
	{
	}

void WMPGPostMortemPanel::DrawContent()
	{
	DrawSource();

	const WMPGPostMortemData* data = m_state.GetData();
	if (!data)
		{
		if (!m_state.IsLoading())
			ImGui::TextDisabled("Charge une ligue ou un tournoi depuis le dashboard, ou entre un code de ligue.");
		return;
		}

	ImGui::Separator();
	DrawGameweeks(*data);
	}

void WMPGPostMortemPanel::DrawSource()
	{
	const bool loading = m_state.IsLoading();

	ImGui::SetNextItemWidth(220.0f);
	const bool entered = ImGui::InputTextWithHint("##Code", "Code ligue (ex. URXNFKHM)", m_code, sizeof(m_code), ImGuiInputTextFlags_EnterReturnsTrue);
	ImGui::SameLine();
	ImGui::BeginDisabled(loading || m_code[0] == '\0');
	if (ImGui::Button("Charger") || (entered && !loading && m_code[0] != '\0'))
		{
		WMPGPostMortemSource source;
		source.code = m_code;
		source.myTeamId = m_state.ResolveTeam(m_code);
		m_state.Load(source);
		}
	ImGui::EndDisabled();

	if (m_state.app.competition)
		{
		ImGui::SameLine();
		ImGui::BeginDisabled(loading);
		if (ImGui::Button("Competition chargee"))
			{
			const WMPGCompetition& competition = *m_state.app.competition;
			if (!competition.IsSimulatedTournament())
				{
				WMPGPostMortemSource source;
				source.code = competition.type == WMPGCompetitionType::Tournament ? competition.id : competition.divisionId;
				source.myTeamId = competition.teamId;
				m_state.Load(source);
				}
			}
		ImGui::EndDisabled();
		}

	if (loading)
		{
		std::string step;
		float progress = 0.0f;
		m_state.GetLoadProgress(step, progress);
		ImGui::ProgressBar(progress, ImVec2(-120.0f, 0.0f), step.c_str());
		ImGui::SameLine();
		if (ImGui::Button("Annuler")) m_state.CancelLoad();
		}

	if (!m_state.GetError().empty())
		ImGui::TextColored(COLOR_BAD, "%s", m_state.GetError().c_str());
	}

void WMPGPostMortemPanel::DrawGameweeks(const WMPGPostMortemData& data)
	{
	ImGui::Text("%s", data.name.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("(%s, %d journee(s) terminee(s))", data.tournament ? "tournoi" : "ligue", static_cast<int>(data.gameweeks.size()));

	// Equipe analysee.
	auto teamLabel = [&](const std::string& id) { return data.TeamName(id) + (id == data.myTeamId ? " (vous)" : ""); };

	ImGui::SetNextItemWidth(260.0f);
	if (ImGui::BeginCombo("Equipe analysee", teamLabel(data.analysedTeamId).c_str()))
		{
		for (const auto& [id, team] : data.teams)
			if (ImGui::Selectable(teamLabel(id).c_str(), id == data.analysedTeamId) && id != data.analysedTeamId && !m_state.IsLoading())
				{
				WMPGPostMortemSource source = m_state.GetSource();
				source.analysedTeamId = id;
				m_state.Load(source);
				}
		ImGui::EndCombo();
		}

	WMPGPostMortemOptions options = m_state.GetOptions();
	if (ImGui::Checkbox("Compos optimales avec le bonus joue", &options.keepBonus))
		m_state.SetOptions(options);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Coche : la compo optimale garde le bonus reellement utilise (McDo+ re-cible sur le meilleur titulaire).\nDecoche : compos optimales sans bonus.");

	const int total = static_cast<int>(data.gameweeks.size());
	if (m_state.IsAnalysing())
		ImGui::TextDisabled("Recherche des compos optimales : %d / %d journee(s)", m_state.GetAnalysedCount(), total);

	const auto& analyses = m_state.GetAnalyses();
	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
	const float height = std::max(200.0f, ImGui::GetContentRegionAvail().y - (data.warnings.empty() ? 0.0f : ImGui::GetFrameHeightWithSpacing()));

	if (ImGui::BeginTable("##Gameweeks", 8, flags, ImVec2(0.0f, height)))
		{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Journee");
		ImGui::TableSetupColumn("Reelle");
		ImGui::TableSetupColumn("Adversaire", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Score");
		ImGui::TableSetupColumn("Pts");
		ImGui::TableSetupColumn("Moyenne");
		ImGui::TableSetupColumn("Meilleure compo");
		ImGui::TableSetupColumn("Pts possibles");
		ImGui::TableHeadersRow();

		for (int i = total - 1; i >= 0; --i)
			{
			const WMPGPostMortemGameweek& gameweek = data.gameweeks[static_cast<std::size_t>(i)];
			const WMPGPostMortemAnalysis* analysis = i < static_cast<int>(analyses.size()) && analyses[static_cast<std::size_t>(i)]
				? &*analyses[static_cast<std::size_t>(i)] : nullptr;
			const WMPGDivisionMatch* match = gameweek.FindMatch(data.analysedTeamId);

			ImGui::TableNextRow();
			ImGui::PushID(i);

			ImGui::TableSetColumnIndex(0);
			char label[32];
			std::snprintf(label, sizeof(label), "J%d", gameweek.gameweek);
			if (ImGui::Selectable(label, m_state.selectedGameweek == i, ImGuiSelectableFlags_SpanAllColumns))
				{
				m_state.selectedGameweek = i;
				m_state.selectedLineup = -1;
				}

			ImGui::TableSetColumnIndex(1);
			ImGui::Text("J%d", gameweek.realGameweek);

			ImGui::TableSetColumnIndex(2);
			if (!match) { ImGui::TextDisabled("pas de match"); ImGui::PopID(); continue; }
			const bool home = match->match.home.teamId == data.analysedTeamId;
			ImGui::TextUnformatted(data.TeamName(home ? match->match.away.teamId : match->match.home.teamId).c_str());

			if (analysis)
				{
				const WMPGPostMortemScore& real = analysis->real.score;
				ImGui::TableSetColumnIndex(3); ImGui::Text("%d - %d", real.goalsFor, real.goalsAgainst);
				ImGui::TableSetColumnIndex(4); ImGui::TextColored(PointsColor(real.points), "%d", real.points);
				ImGui::TableSetColumnIndex(5); ImGui::Text("%.2f", real.average);

				const int best = BestOptimal(*analysis);
				if (best >= 0)
					{
					const WMPGPostMortemLineup& lineup = analysis->optimal[static_cast<std::size_t>(best)];
					ImGui::TableSetColumnIndex(6); ImGui::Text("%s : %d - %d (%.2f)", lineup.composition.c_str(), lineup.score.goalsFor, lineup.score.goalsAgainst, lineup.score.average);
					ImGui::TableSetColumnIndex(7); ImGui::TextColored(PointsColor(lineup.score.points), "%d", lineup.score.points);
					}
				}
			else if (match->serverHomeScore && match->serverAwayScore)
				{
				const int goalsFor = home ? *match->serverHomeScore : *match->serverAwayScore;
				const int goalsAgainst = home ? *match->serverAwayScore : *match->serverHomeScore;
				ImGui::TableSetColumnIndex(3); ImGui::Text("%d - %d", goalsFor, goalsAgainst);
				ImGui::TableSetColumnIndex(6); ImGui::TextDisabled("...");
				}

			ImGui::PopID();
			}

		ImGui::EndTable();
		}

	if (!data.warnings.empty() && ImGui::CollapsingHeader(("Avertissements (" + std::to_string(data.warnings.size()) + ")").c_str()))
		for (const std::string& warning : data.warnings)
			ImGui::BulletText("%s", warning.c_str());
	}

// --- Detail d'un match passe -------------------------------------------------------------

WMPGPostMortemMatchPanel::WMPGPostMortemMatchPanel(WMPGPostMortemState& state)
	: Water::WUIPanel("PostMortemMatch", "Post mortem - Match", true),
	m_state(state)
	{
	}

void WMPGPostMortemMatchPanel::DrawContent()
	{
	const WMPGPostMortemAnalysis* analysis = SelectedAnalysis(m_state);
	if (!analysis) return;

	const WMPGPostMortemData& data = *m_state.GetData();
	const WMPGPostMortemGameweek& gameweek = data.gameweeks[static_cast<std::size_t>(m_state.selectedGameweek)];
	const WMPGPostMortemLineup& lineup = *SelectedLineup(*analysis, m_state.selectedLineup);

	ImGui::SetNextItemWidth(260.0f);
	if (ImGui::BeginCombo("Compo", LineupLabel(lineup).c_str()))
		{
		if (ImGui::Selectable(LineupLabel(analysis->real).c_str(), lineup.real)) m_state.selectedLineup = -1;
		for (std::size_t i = 0; i < analysis->optimal.size(); ++i)
			if (ImGui::Selectable(LineupLabel(analysis->optimal[i]).c_str(), &lineup == &analysis->optimal[i]))
				m_state.selectedLineup = static_cast<int>(i);
		ImGui::EndCombo();
		}

	ImGui::Text("%s %d (J%d du championnat)", data.tournament ? "Tour" : "Journee", gameweek.gameweek, gameweek.realGameweek);

	const WMPGMatch& match = lineup.match;
	ImGui::SetWindowFontScale(1.6f);
	ImGui::Text("%s  %d - %d  %s", data.TeamName(match.home.teamId).c_str(), lineup.result.home.score, lineup.result.away.score, data.TeamName(match.away.teamId).c_str());
	ImGui::SetWindowFontScale(1.0f);

	if (lineup.real)
		{
		const WMPGDivisionMatch* source = gameweek.FindMatch(data.analysedTeamId);
		if (source && source->serverHomeScore && source->serverAwayScore)
			{
			const bool same = *source->serverHomeScore == lineup.result.home.score && *source->serverAwayScore == lineup.result.away.score;
			if (same) ImGui::TextDisabled("Score MPG officiel : %d - %d", *source->serverHomeScore, *source->serverAwayScore);
			else ImGui::TextColored(COLOR_WARNING, "Score MPG officiel : %d - %d (different du calcul)", *source->serverHomeScore, *source->serverAwayScore);
			}
		}
	else
		{
		ImGui::TextDisabled("Compo rejouee avec les notes reelles de la journee, contre la compo finale de l'adversaire.");
		if (!lineup.complete)
			ImGui::TextColored(COLOR_WARNING, "Pas assez de joueurs notes a un poste : Rotaldo(s) dans cette formation.");
		}

	ImGui::Separator();
	DrawTeams(lineup, data, m_state.app);
	}

// --- Compos optimales --------------------------------------------------------------------

WMPGPostMortemLineupsPanel::WMPGPostMortemLineupsPanel(WMPGPostMortemState& state)
	: Water::WUIPanel("PostMortemLineups", "Post mortem - Compos optimales", true),
	m_state(state)
	{
	}

void WMPGPostMortemLineupsPanel::DrawContent()
	{
	const WMPGPostMortemAnalysis* analysis = SelectedAnalysis(m_state);
	if (!analysis) return;

	const WMPGPostMortemData& data = *m_state.GetData();
	const WMPGPostMortemGameweek& gameweek = data.gameweeks[static_cast<std::size_t>(m_state.selectedGameweek)];
	const int best = BestOptimal(*analysis);

	ImGui::Text("%s %d - %s contre %s", data.tournament ? "Tour" : "Journee", gameweek.gameweek,
		data.TeamName(data.analysedTeamId).c_str(), data.TeamName(analysis->opponentId).c_str());
	ImGui::TextDisabled("Compo optimale : meilleur differentiel de buts contre l'adversaire reel, puis meilleure moyenne d'equipe. Clic : detail dans Post mortem - Match.");

	std::vector<const WMPGPostMortemLineup*> lineups = { &analysis->real };
	for (const WMPGPostMortemLineup& lineup : analysis->optimal) lineups.push_back(&lineup);

	auto select = [&](std::size_t row) { m_state.selectedLineup = static_cast<int>(row) - 1; };
	auto selected = [&](std::size_t row) { return m_state.selectedLineup == static_cast<int>(row) - 1 || (row == 0 && m_state.selectedLineup >= static_cast<int>(analysis->optimal.size())); };

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;

	if (ImGui::BeginTable("##Lineups", 6, flags))
		{
		ImGui::TableSetupColumn("Compo");
		ImGui::TableSetupColumn("Score");
		ImGui::TableSetupColumn("Diff");
		ImGui::TableSetupColumn("Moyenne");
		ImGui::TableSetupColumn("Pts");
		ImGui::TableSetupColumn("Titulaires", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();

		for (std::size_t row = 0; row < lineups.size(); ++row)
			{
			const WMPGPostMortemLineup& lineup = *lineups[row];
			ImGui::TableNextRow();
			ImGui::PushID(static_cast<int>(row));

			ImGui::TableSetColumnIndex(0);
			std::string label = lineup.real ? "Reelle " + lineup.composition : lineup.composition;
			if (!lineup.real && static_cast<int>(row) - 1 == best) label += " *";
			if (!lineup.complete) label += " (Rotaldo)";
			if (ImGui::Selectable(label.c_str(), selected(row), ImGuiSelectableFlags_SpanAllColumns)) select(row);

			ImGui::TableSetColumnIndex(1); ImGui::Text("%d - %d", lineup.score.goalsFor, lineup.score.goalsAgainst);
			ImGui::TableSetColumnIndex(2); ImGui::Text("%+d", lineup.score.goalsFor - lineup.score.goalsAgainst);
			ImGui::TableSetColumnIndex(3); ImGui::Text("%.2f", lineup.score.average);
			ImGui::TableSetColumnIndex(4); ImGui::TextColored(PointsColor(lineup.score.points), "%d", lineup.score.points);
			ImGui::TableSetColumnIndex(5); ImGui::TextUnformatted(StartersText(lineup).c_str());

			ImGui::PopID();
			}
		ImGui::EndTable();
		}

	// Contre tous les coachs de la journee.
	std::vector<std::string> opponents;
	for (const auto& [team, score] : analysis->real.versus) opponents.push_back(team);
	if (opponents.size() <= 1) return;

	ImGui::Spacing();
	ImGui::Text("Contre la compo finale de chaque coach de la journee");
	ImGui::TextDisabled("Meme cote du terrain que le vrai match. * : adversaire reel. Cellule : score (couleur = points).");

	const int columns = static_cast<int>(opponents.size()) + 3;
	if (ImGui::BeginTable("##Versus", columns, flags | ImGuiTableFlags_ScrollX))
		{
		ImGui::TableSetupColumn("Compo");
		for (const std::string& team : opponents)
			ImGui::TableSetupColumn((data.TeamShortName(team) + (team == analysis->opponentId ? " *" : "")).c_str());
		ImGui::TableSetupColumn("Pts moy");
		ImGui::TableSetupColumn("V / N / D");
		ImGui::TableHeadersRow();

		for (std::size_t row = 0; row < lineups.size(); ++row)
			{
			const WMPGPostMortemLineup& lineup = *lineups[row];
			ImGui::TableNextRow();
			ImGui::PushID(static_cast<int>(row));

			ImGui::TableSetColumnIndex(0);
			if (ImGui::Selectable(lineup.real ? ("Reelle " + lineup.composition).c_str() : lineup.composition.c_str(), selected(row), ImGuiSelectableFlags_SpanAllColumns)) select(row);

			int points = 0, wins = 0, draws = 0, losses = 0;
			for (std::size_t c = 0; c < opponents.size(); ++c)
				{
				ImGui::TableSetColumnIndex(static_cast<int>(c) + 1);
				const auto score = lineup.versus.find(opponents[c]);
				if (score == lineup.versus.end()) continue;
				ImGui::TextColored(PointsColor(score->second.points), "%d - %d", score->second.goalsFor, score->second.goalsAgainst);
				points += score->second.points;
				wins += score->second.points == 3;
				draws += score->second.points == 1;
				losses += score->second.points == 0;
				}

			ImGui::TableSetColumnIndex(static_cast<int>(opponents.size()) + 1);
			ImGui::Text("%.2f", static_cast<double>(points) / static_cast<double>(opponents.size()));
			ImGui::TableSetColumnIndex(static_cast<int>(opponents.size()) + 2);
			ImGui::Text("%d / %d / %d", wins, draws, losses);

			ImGui::PopID();
			}
		ImGui::EndTable();
		}
	}

// --- Statistiques par formation ----------------------------------------------------------

WMPGPostMortemStatsPanel::WMPGPostMortemStatsPanel(WMPGPostMortemState& state)
	: Water::WUIPanel("PostMortemStats", "Post mortem - Statistiques", true),
	m_state(state)
	{
	}

void WMPGPostMortemStatsPanel::DrawContent()
	{
	const WMPGPostMortemData* data = m_state.GetData();
	if (!data)
		{
		ImGui::TextDisabled(m_state.IsLoading() ? "Chargement..." : "Aucune ligue chargee (fenetre Post mortem).");
		return;
		}

	ImGui::Checkbox("Comparer a tous les coachs de chaque journee", &m_state.compareWithAll);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Coche : chaque compo est jouee contre la compo finale de chaque coach de la journee (moyenne par journee).\nDecoche : seulement contre l'adversaire reel.");

	// Lignes : compo reelle, meilleure formation a posteriori, puis chaque formation.
	std::vector<std::string> compositions;
	int analysed = 0;
	for (const auto& analysis : m_state.GetAnalyses())
		{
		if (!analysis) continue;
		analysed++;
		for (const WMPGPostMortemLineup& lineup : analysis->optimal)
			if (std::find(compositions.begin(), compositions.end(), lineup.composition) == compositions.end())
				compositions.push_back(lineup.composition);
		}

	ImGui::SameLine();
	ImGui::TextDisabled("%d journee(s) analysee(s)%s", analysed, m_state.IsAnalysing() ? " (analyse en cours)" : "");
	if (analysed == 0) return;

	const bool all = m_state.compareWithAll;
	struct Row { std::string label; Totals totals; std::vector<std::optional<double>> points; };
	std::vector<Row> rows;
	rows.push_back({ "Compo reelle" });
	rows.push_back({ "Meilleure formation (a posteriori)" });
	for (const std::string& composition : compositions) rows.push_back({ composition });

	std::vector<int> gameweekNumbers;
	const auto& analyses = m_state.GetAnalyses();
	for (std::size_t g = 0; g < analyses.size(); ++g)
		{
		const auto& analysis = analyses[g];
		if (!analysis) continue;
		gameweekNumbers.push_back(analysis->gameweek);

		auto add = [&](Row& row, const WMPGPostMortemLineup* lineup)
			{
			if (!lineup) { row.points.push_back(std::nullopt); return; }
			const auto scores = Scores(*lineup, all);
			row.totals.Add(scores);
			double points = 0.0;
			for (const WMPGPostMortemScore* score : scores) points += score->points;
			row.points.push_back(scores.empty() ? std::nullopt : std::optional<double>(points / static_cast<double>(scores.size())));
			};

		add(rows[0], &analysis->real);
		const int best = BestOptimal(*analysis);
		add(rows[1], best >= 0 ? &analysis->optimal[static_cast<std::size_t>(best)] : nullptr);

		for (std::size_t c = 0; c < compositions.size(); ++c)
			{
			const WMPGPostMortemLineup* found = nullptr;
			for (const WMPGPostMortemLineup& lineup : analysis->optimal)
				if (lineup.composition == compositions[c]) found = &lineup;
			add(rows[c + 2], found);
			}
		}

	// Meilleure formation fixe (points par match).
	std::size_t bestRow = 2;
	for (std::size_t r = 2; r < rows.size(); ++r)
		if (rows[r].totals.PerMatch(rows[r].totals.points) > rows[bestRow].totals.PerMatch(rows[bestRow].totals.points))
			bestRow = r;

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	if (ImGui::BeginTable("##Stats", 11, flags))
		{
		ImGui::TableSetupColumn("Compo", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Journees");
		ImGui::TableSetupColumn("Pts / match");
		ImGui::TableSetupColumn("Total pts");
		ImGui::TableSetupColumn("V %");
		ImGui::TableSetupColumn("N %");
		ImGui::TableSetupColumn("D %");
		ImGui::TableSetupColumn("Buts pour");
		ImGui::TableSetupColumn("Buts contre");
		ImGui::TableSetupColumn("Diff");
		ImGui::TableSetupColumn("Moyenne");
		ImGui::TableHeadersRow();

		for (std::size_t r = 0; r < rows.size(); ++r)
			{
			const Totals& t = rows[r].totals;
			ImGui::TableNextRow();

			ImGui::TableSetColumnIndex(0);
			if (r == bestRow) ImGui::TextColored(COLOR_GOOD, "%s *", rows[r].label.c_str());
			else if (r < 2) ImGui::Text("%s", rows[r].label.c_str());
			else ImGui::Text("Optimale %s", rows[r].label.c_str());

			ImGui::TableSetColumnIndex(1); ImGui::Text("%d", t.gameweeks);
			ImGui::TableSetColumnIndex(2); ImGui::TextColored(PointsColor(t.PerMatch(t.points)), "%.2f", t.PerMatch(t.points));
			ImGui::TableSetColumnIndex(3); ImGui::Text("%.1f", t.points);
			ImGui::TableSetColumnIndex(4); ImGui::Text("%.0f", 100.0 * t.PerMatch(t.wins));
			ImGui::TableSetColumnIndex(5); ImGui::Text("%.0f", 100.0 * t.PerMatch(t.draws));
			ImGui::TableSetColumnIndex(6); ImGui::Text("%.0f", 100.0 * t.PerMatch(t.losses));
			ImGui::TableSetColumnIndex(7); ImGui::Text("%.2f", t.PerMatch(t.goalsFor));
			ImGui::TableSetColumnIndex(8); ImGui::Text("%.2f", t.PerMatch(t.goalsAgainst));
			ImGui::TableSetColumnIndex(9); ImGui::Text("%+.2f", t.PerMatch(t.goalsFor - t.goalsAgainst));
			ImGui::TableSetColumnIndex(10); ImGui::Text("%.2f", t.PerMatch(t.average));
			}
		ImGui::EndTable();
		}

	ImGui::TextDisabled("* : formation fixe qui aurait rapporte le plus de points. Les compos optimales sont choisies contre l'adversaire reel.");

	// Points par journee.
	if (ImGui::CollapsingHeader("Points par journee"))
		{
		const int columns = static_cast<int>(gameweekNumbers.size()) + 1;
		if (columns <= 64 && ImGui::BeginTable("##StatsByGameweek", columns, flags | ImGuiTableFlags_ScrollX))
			{
			ImGui::TableSetupColumn("Compo");
			for (const int number : gameweekNumbers)
				ImGui::TableSetupColumn(("J" + std::to_string(number)).c_str());
			ImGui::TableHeadersRow();

			for (std::size_t r = 0; r < rows.size(); ++r)
				{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%s", r < 2 ? rows[r].label.c_str() : ("Optimale " + rows[r].label).c_str());
				for (std::size_t g = 0; g < rows[r].points.size(); ++g)
					{
					ImGui::TableSetColumnIndex(static_cast<int>(g) + 1);
					if (!rows[r].points[g]) { ImGui::TextDisabled("-"); continue; }
					const double points = *rows[r].points[g];
					if (all) ImGui::TextColored(PointsColor(points), "%.1f", points);
					else ImGui::TextColored(PointsColor(points), "%.0f", points);
					}
				}
			ImGui::EndTable();
			}
		}
	}
