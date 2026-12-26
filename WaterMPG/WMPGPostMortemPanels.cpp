#include "WMPGPostMortemPanels.h"

#include "WMPGApiDataProvider.h"
#include "WMPGAppState.h"
#include "WMPGCache.h"
#include "WMPGDistributionView.h"
#include "WMPGMatchView.h"
#include "WMPGMonteCarloLineupOptimizer.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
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

	constexpr int REAL_LINEUP = -1;
	constexpr int RECOMMENDED_LINEUP = -2;

	const WMPGPostMortemLineup* SelectedLineup(const WMPGPostMortemAnalysis& analysis, int index)
		{
		if (index == RECOMMENDED_LINEUP && analysis.recommended) return &*analysis.recommended;
		if (index < 0 || index >= static_cast<int>(analysis.optimal.size())) return &analysis.real;
		return &analysis.optimal[static_cast<std::size_t>(index)];
		}

	std::string LineupLabel(const WMPGPostMortemLineup& lineup)
		{
		if (lineup.real) return "Compo reelle (" + lineup.composition + ")";
		if (lineup.recommended) return "Optimiseur (" + lineup.composition + ")";
		return "Optimale " + lineup.composition;
		}

	std::string ShortLabel(const WMPGPostMortemLineup& lineup)
		{
		if (lineup.real) return "Reelle " + lineup.composition;
		if (lineup.recommended) return "Optimiseur " + lineup.composition;
		return lineup.composition;
		}

	// Lignes des tableaux : compo reelle, compo de l'optimiseur, puis les optimales (code de selectedLineup).
	std::vector<std::pair<const WMPGPostMortemLineup*, int>> Lineups(const WMPGPostMortemAnalysis& analysis)
		{
		std::vector<std::pair<const WMPGPostMortemLineup*, int>> lineups = { { &analysis.real, REAL_LINEUP } };
		if (analysis.recommended) lineups.push_back({ &*analysis.recommended, RECOMMENDED_LINEUP });
		for (std::size_t i = 0; i < analysis.optimal.size(); ++i) lineups.push_back({ &analysis.optimal[i], static_cast<int>(i) });
		return lineups;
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

	// Infobulle de l'element precedent : matchs simules par l'optimiseur la veille, resultat reel marque.
	// Prevision de l'optimiseur pour la compo (la sienne, ou la compo reelle / optimale evaluee avec ses infos de la veille).
	void ForecastTooltip(const WMPGPostMortemLineup& lineup)
		{
		const std::optional<WMPGLineupEvaluation>& forecast = lineup.expected ? lineup.expected : lineup.forecast;
		if (!forecast) return;
		const WMPGTeamResult& mine = lineup.home ? lineup.result.home : lineup.result.away;
		const WMPGTeamResult& theirs = lineup.home ? lineup.result.away : lineup.result.home;
		WMPGDistributionStyle style = WMPGMatchNoteStyle("Prevision de l'optimiseur, avec les infos de la veille, pour cette compo (" + lineup.composition + ")");
		style.actual = WMPGMatchNote(mine.score, theirs.score, mine.average, theirs.average);
		WMPGDistributionTooltip(forecast->distribution, style);
		}

	// Esperance avant match (points attendus) ; survol : detail et chance = points obtenus - esperance.
	void ExpectationCell(const WMPGPostMortemLineup& lineup)
		{
		if (!lineup.expected) { ImGui::TextDisabled("-"); return; }
		const WMPGLineupEvaluation& e = *lineup.expected;
		ImGui::TextColored(PointsColor(e.expectedPoints), "%.2f", e.expectedPoints);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Esperance avant match (optimiseur, infos de la veille) : %.2f pts\nV %.0f %%  N %.0f %%  D %.0f %%, buts %.1f - %.1f\n"
				"Points obtenus %d : chance %+.2f pt(s)%s",
				e.expectedPoints, 100.0 * e.win, 100.0 * e.draw, 100.0 * e.loss, e.goalsFor, e.goalsAgainst,
				lineup.score.points, lineup.score.points - e.expectedPoints,
				lineup.real ? "\nCompo d'origine (avant remplacements) avec son banc et ses remplacements tactiques."
				: !lineup.recommended ? "\nCompo optimale sans banc : banc et remplacements tactiques ajoutes par l'optimiseur." : "");
		}

	// Remplacements tactiques prevus par l'optimiseur et ce qu'ils ont donne avec les notes reelles.
	void DrawPlannedSubs(const WMPGPostMortemLineup& lineup)
		{
		const WMPGMatch& match = lineup.match;
		const WMPGTeamSheet& sheet = lineup.home ? match.home : match.away;
		const WMPGTeamResult& result = lineup.home ? lineup.result.home : lineup.result.away;

		if (sheet.tacticalSubs.empty())
			{
			ImGui::TextDisabled("Remplacements tactiques prevus : aucun.");
			return;
			}

		ImGui::TextUnformatted("Remplacements tactiques prevus :");
		auto valid = [&](int index) { return index >= 0 && index < static_cast<int>(match.players.size()); };
		auto player = [&](int index) -> const WMPGMatchPlayer& { return match.players[static_cast<std::size_t>(index)]; };
		auto played = [&](int index) { return player(index).state == WMPGPerformanceState::Played; };

		for (const WMPGTacticalSub& sub : sheet.tacticalSubs)
			{
			if (!valid(sub.starter) || !valid(sub.sub)) continue;

			const WMPGMatchPlayer& starter = player(sub.starter);
			const WMPGMatchPlayer& substitute = player(sub.sub);
			ImGui::Bullet();
			ImGui::Text("%s -> %s si note < %.1f :", starter.name.c_str(), substitute.name.c_str(), sub.threshold);
			ImGui::SameLine();

			const WMPGLineupEntry* applied = nullptr;
			const WMPGLineupEntry* subUsed = nullptr;
			for (const WMPGLineupEntry& entry : result.lineup)
				{
				if (entry.player == sub.sub && entry.replaced == sub.starter && entry.origin == WMPGLineupOrigin::TacticalSub) applied = &entry;
				else if (entry.player == sub.sub) subUsed = &entry;
				}

			if (applied)
				ImGui::TextColored(COLOR_GOOD, "effectue (%.1f remplace par %.1f)", starter.rating, substitute.rating);
			else if (!played(sub.starter))
				ImGui::TextDisabled("titulaire sans note (remplace par le banc)");
			else if (starter.rating >= sub.threshold)
				ImGui::TextDisabled("non declenche (%.1f)", starter.rating);
			else if (!played(sub.sub))
				ImGui::TextColored(COLOR_BAD, "non effectue : %s sans note (titulaire %.1f)", substitute.name.c_str(), starter.rating);
			else if (subUsed && valid(subUsed->replaced))
				ImGui::TextColored(COLOR_WARNING, "non effectue : %s deja entre pour %s", substitute.name.c_str(), player(subUsed->replaced).name.c_str());
			else
				ImGui::TextColored(COLOR_WARNING, "non effectue (titulaire %.1f, remplacant %.1f)", starter.rating, substitute.rating);
			}
		}

	// Detail d'une compo rejouee (score, explication, equipes, deroulement) : Post mortem - Match
	// et le detail sous le tableau des journees.
	void DrawLineupDetail(const WMPGPostMortemLineup& lineup, const WMPGPostMortemData& data, const WMPGPostMortemGameweek& gameweek,
		WMPGAppState& app, float scoreScale)
		{
		const WMPGMatch& match = lineup.match;
		ImGui::SetWindowFontScale(scoreScale);
		ImGui::TextWrapped("%s  %d - %d  %s", data.TeamName(match.home.teamId).c_str(), lineup.result.home.score, lineup.result.away.score, data.TeamName(match.away.teamId).c_str());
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
		else if (lineup.recommended)
			{
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TextWrapped("Compo que l'optimiseur aurait recommandee la veille (donnees et statuts MPG de l'epoque, corrections manuelles), rejouee avec les notes reelles :"
				" les titulaires sans note sont remplaces par le banc comme dans un vrai match.");
			if (lineup.forecast)
				{
				ImGui::TextWrapped("Prevision de l'optimiseur : %.2f pts attendus (V %.0f %% / N %.0f %% / D %.0f %%), buts %.1f - %.1f.", lineup.forecast->expectedPoints,
					lineup.forecast->win * 100.0, lineup.forecast->draw * 100.0, lineup.forecast->loss * 100.0, lineup.forecast->goalsFor, lineup.forecast->goalsAgainst);
				ForecastTooltip(lineup);
				}
			std::string unavailable;
			for (const std::string& name : lineup.unavailable) unavailable += (unavailable.empty() ? "" : ", ") + name;
			ImGui::TextWrapped("Indisponibles pour l'optimiseur : %s", unavailable.empty() ? "aucun" : unavailable.c_str());
			ImGui::PopStyleColor();
			DrawPlannedSubs(lineup);
			}
		else
			{
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TextWrapped("Compo rejouee avec les notes reelles de la journee, contre la compo finale de l'adversaire.");
			ImGui::PopStyleColor();
			if (!lineup.complete)
				ImGui::TextColored(COLOR_WARNING, "Pas assez de joueurs notes a un poste : Rotaldo(s) dans cette formation.");
			}

		ImGui::Separator();
		DrawTeams(lineup, data, app);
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

// Arrete (en attendant leur fin) le chargement et l'analyse en cours, puis charge la source en
// arriere-plan. m_data n'est remplace qu'a la fin du chargement (Update).
void WMPGPostMortemState::Load(const WMPGPostMortemSource& source)
	{
	CancelLoad();
	StopAnalysis();

	m_source = source;
	m_error.clear();

	auto job = std::make_shared<LoadJob>();
	m_loadJob = job;

	const WMPGClient client = app.client; // copie : l'interface peut changer le token (reconnexion)
	const WMPGCache cache(WMPGGetDataDirectory() / "cache");

	m_loadFuture = std::async(std::launch::async, [client, cache, source, job]()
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
			// Les donnees precedentes concernaient une autre source (m_source est deja la
			// nouvelle) : on les retire, sinon elles resteraient affichees sous le nom de la
			// nouvelle source et StartPostMortem ne relancerait jamais le chargement.
			m_error = exception.what();
			m_data.reset();
			m_analyses.clear();
			m_analysedCount = 0;
			}
		m_loadJob.reset();
		}

	if (m_analysisFuture.valid() && m_analysisFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
		try { m_analysisFuture.get(); }
		catch (const std::exception& exception) { m_error = std::string("Analyse : ") + exception.what(); }
		}

	// Journees analysees depuis l'image precedente. Une journee peut arriver deux fois : compos
	// reelle et optimales d'abord, puis la meme analyse completee de la compo de l'optimiseur.
	if (m_analysisJob)
		{
		std::lock_guard lock(m_analysisJob->mutex);
		for (auto& [index, analysis] : m_analysisJob->done)
			if (index < m_analyses.size())
				{
				if (!m_analyses[index]) m_analysedCount++;
				m_analyses[index] = std::move(analysis);
				}
		m_analysisJob->done.clear();
		if (!m_analysisJob->error.empty()) m_recommendationError = m_analysisJob->error;
		if (m_analysisJob->fullData && m_data)
			{
			m_fullData = m_analysisJob->fullData;
			m_fullDataChampionship = m_data->championshipId;
			m_analysisJob->fullData.reset();
			}
		}
	}

void WMPGPostMortemState::SetOptions(const WMPGPostMortemOptions& options)
	{
	if (options == m_options) return;
	m_options = options;
	StartAnalysis();
	}

std::string WMPGPostMortemState::GetAnalysisStep() const
	{
	if (!m_analysisJob) return {};
	std::lock_guard lock(m_analysisJob->mutex);
	return m_analysisJob->step;
	}

// Repart de zero (toutes les journees a recalculer). Le thread ne travaille que sur des copies
// (donnees, options, corrections, reglages de l'optimiseur) : rien de partage avec l'interface
// hormis le client API et le job.
void WMPGPostMortemState::StartAnalysis()
	{
	StopAnalysis();
	if (!m_data) return;

	m_analyses.assign(m_data->gameweeks.size(), std::nullopt);
	m_analysedCount = 0;
	m_recommendationError.clear();

	auto job = std::make_shared<AnalysisJob>();
	m_analysisJob = job;

	const std::shared_ptr<const WMPGPostMortemData> data = m_data;
	const WMPGPostMortemOptions options = m_options;
	const std::shared_ptr<const WMPGMercatoDataSet> fullData = m_fullDataChampionship == data->championshipId ? m_fullData : nullptr;
	const WMPGClient client = app.client; // copie : l'interface peut changer le token (reconnexion)

	// Corrections manuelles du championnat (copie lue maintenant).
	WMPGCorrectionSet corrections;
	corrections.Load(data->championshipId);
	m_correctionsStamp = app.correctionsGeneration;

	// Reglages de l'optimiseur de compo de l'application (copie : le calcul tourne dans un autre thread).
	std::map<std::string, double> parameters;
	WMPGLineupOptimizer& selected = app.engine.GetLineupOptimizers().Selected();
	if (selected.GetId() == "montecarlo")
		for (const WMPGParameter& parameter : selected.GetParameters().GetParameters())
			parameters[parameter.id] = parameter.value;

	m_analysisFuture = std::async(std::launch::async, [job, data, options, fullData, parameters, corrections, client]()
		{
		auto setStep = [&](const std::string& step) { std::lock_guard lock(job->mutex); job->step = step; };

		// 1. Compos reelles et optimales (rapide), journees les plus recentes d'abord.
		const WMPGMatchEngine engine;
		std::vector<std::optional<WMPGPostMortemAnalysis>> firstPass(data->gameweeks.size());   // Compos a evaluer par l'optimiseur (3).
		for (std::size_t i = data->gameweeks.size(); i-- > 0;)
			{
			if (job->cancel) return;
			std::optional<WMPGPostMortemAnalysis> analysis = WMPGAnalysePostMortem(*data, data->gameweeks[i], engine, options, &job->cancel);
			if (job->cancel) return;
			if (options.compareOptimizer) firstPass[i] = analysis;

			std::lock_guard lock(job->mutex);
			job->done.emplace_back(i, std::move(analysis));
			}

		if (!options.compareOptimizer || data->analysedTeamId.empty()) return;

		// 2. Donnees completes du championnat (detail de chaque joueur, ClubElo de la veille de chaque journee).
		std::shared_ptr<const WMPGMercatoDataSet> full = fullData;
		if (!full)
			{
			try
				{
				WMPGCompetition competition;
				competition.type = WMPGCompetitionType::League;
				competition.id = "postmortem";
				competition.name = data->name;
				competition.championshipId = data->championshipId;

				WMPGLoadOptions loadOptions;
				loadOptions.loadPlayerDetails = true;
				loadOptions.clubEloHistory = true;
				loadOptions.externalStatuses = false;
				loadOptions.cancelRequested = &job->cancel;

				WMPGApiDataProvider provider(client, WMPGCache(WMPGGetDataDirectory() / "cache"));
				full = std::make_shared<const WMPGMercatoDataSet>(provider.Load(competition, loadOptions, [&](const std::string& step, float progress)
					{
					setStep("Donnees du championnat pour l'optimiseur : " + step + " (" + std::to_string(static_cast<int>(progress * 100.0f)) + " %)");
					}));
				}
			catch (const std::exception& exception)
				{
				if (job->cancel) return;
				std::lock_guard lock(job->mutex);
				job->error = std::string("Compo de l'optimiseur indisponible : ") + exception.what();
				return;
				}

			std::lock_guard lock(job->mutex);
			job->fullData = full;
			}

		// 3. Compo recommandee la veille de chaque journee, rejouee avec les notes reelles.
		WMPGMonteCarloLineupOptimizer optimizer;
		for (const auto& [id, value] : parameters) optimizer.GetParameters().Set(id, value);
		optimizer.GetParameters().Set("robustness", 0);   // Diagnostic non affiche ici.

		std::atomic<int> finished = 0;
		auto progress = [&](int count)
			{
			setStep("Optimiseur de compo : " + std::to_string(count) + " / " + std::to_string(data->gameweeks.size())
				+ (data->tournament ? " tours calcules" : " journees calculees"));
			};
		progress(0);
		WMPGRecommendPostMortems(*data, *full, optimizer, &job->cancel, options.useMpgStatuses, &corrections, false, false, firstPass,
			[&](std::size_t i, std::optional<WMPGPostMortemRecommendation> recommendation, double)
			{
			if (recommendation)
				{
				std::optional<WMPGPostMortemAnalysis> analysis = WMPGAnalysePostMortem(*data, data->gameweeks[i], engine, options, &job->cancel, &*recommendation);
				if (job->cancel) return;
				std::lock_guard lock(job->mutex);
				job->done.emplace_back(i, std::move(analysis));
				}
			progress(++finished);
			});
		if (job->cancel) return;
		setStep({});
		});
	}

bool WMPGPostMortemState::AreCorrectionsOutdated() const
	{
	return m_data && m_options.compareOptimizer && m_correctionsStamp >= 0 && m_correctionsStamp != app.correctionsGeneration;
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

	ImGui::SameLine();
	if (ImGui::Checkbox("Comparer a l'optimiseur de compo", &options.compareOptimizer))
		m_state.SetOptions(options);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Compo que l'optimiseur de compo (reglages actuels) aurait recommandee la veille de chaque journee :\n"
			"donnees de l'epoque, effectifs de l'epoque, tous les joueurs disponibles (statuts de l'epoque inconnus),\n"
			"seul bonus disponible : celui reellement joue. Elle est rejouee avec les notes reelles (banc et remplacements compris).\n"
			"Le premier calcul charge le detail de tous les joueurs du championnat (en cache ensuite).");

	if (options.compareOptimizer)
		{
		ImGui::SameLine();
		if (ImGui::Checkbox("Statuts MPG de l'epoque", &options.useMpgStatuses))
			m_state.SetOptions(options);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Coche : l'optimiseur tient compte des blessures, suspensions et absences publiees par MPG pour chaque journee\n"
				"(listes parfois incompletes : a completer par des corrections dans la fenetre Joueur).\nDecoche : tous les joueurs disponibles.\n"
				"Les corrections manuelles du championnat s'appliquent dans les deux cas.");
		}

	if (m_state.AreCorrectionsOutdated())
		{
		ImGui::TextColored(COLOR_WARNING, "Corrections modifiees depuis l'analyse.");
		ImGui::SameLine();
		if (ImGui::SmallButton("Relancer l'analyse")) m_state.RestartAnalysis();
		}

	const int total = static_cast<int>(data.gameweeks.size());
	if (m_state.IsAnalysing())
		{
		const std::string step = m_state.GetAnalysisStep();
		if (!step.empty()) ImGui::TextDisabled("%s", step.c_str());
		else ImGui::TextDisabled("Recherche des compos optimales : %d / %d journee(s)", m_state.GetAnalysedCount(), total);
		}
	if (!m_state.GetRecommendationError().empty())
		ImGui::TextColored(COLOR_WARNING, "%s", m_state.GetRecommendationError().c_str());

	const auto& analyses = m_state.GetAnalyses();
	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
	const WMPGPostMortemAnalysis* selectedAnalysis = m_state.selectedGameweek >= 0 && m_state.selectedGameweek < static_cast<int>(analyses.size())
		&& analyses[static_cast<std::size_t>(m_state.selectedGameweek)] ? &*analyses[static_cast<std::size_t>(m_state.selectedGameweek)] : nullptr;
	const float available = ImGui::GetContentRegionAvail().y - (data.warnings.empty() ? 0.0f : ImGui::GetFrameHeightWithSpacing());
	float height = std::max(200.0f, available);
	if (selectedAnalysis)
		{
		// Place pour le detail des compos sous le tableau : le tableau defile au-dela de 35 % de la hauteur.
		const float rows = (static_cast<float>(total) + 1.0f) * (ImGui::GetTextLineHeight() + 2.0f * ImGui::GetStyle().CellPadding.y) + 4.0f;
		height = std::max(120.0f, std::min(rows, available * 0.35f));
		}

	if (ImGui::BeginTable("##Gameweeks", 13, flags, ImVec2(0.0f, height)))
		{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Journee");
		ImGui::TableSetupColumn("Reelle");
		ImGui::TableSetupColumn("Adversaire", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Score");
		ImGui::TableSetupColumn("Pts");
		ImGui::TableSetupColumn("Esp.");
		ImGui::TableSetupColumn("Moyenne");
		ImGui::TableSetupColumn("Optimiseur");
		ImGui::TableSetupColumn("Pts optim.");
		ImGui::TableSetupColumn("Esp. optim.");
		ImGui::TableSetupColumn("Meilleure compo");
		ImGui::TableSetupColumn("Pts possibles");
		ImGui::TableSetupColumn("Esp. meilleure");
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
				if (analysis->recommended) { ImGui::TableSetColumnIndex(5); ExpectationCell(analysis->real); }
				ImGui::TableSetColumnIndex(6); ImGui::Text("%.2f", real.average);

				if (analysis->recommended)
					{
					const WMPGPostMortemLineup& lineup = *analysis->recommended;
					ImGui::TableSetColumnIndex(7); ImGui::Text("%s : %d - %d (%.2f)", lineup.composition.c_str(), lineup.score.goalsFor, lineup.score.goalsAgainst, lineup.score.average);
					ForecastTooltip(lineup);
					ImGui::TableSetColumnIndex(8); ImGui::TextColored(PointsColor(lineup.score.points), "%d", lineup.score.points);
					ImGui::TableSetColumnIndex(9); ExpectationCell(lineup);
					}
				else if (m_state.GetOptions().compareOptimizer && m_state.IsAnalysing())
					{
					ImGui::TableSetColumnIndex(7); ImGui::TextDisabled("...");
					}

				const int best = BestOptimal(*analysis);
				if (best >= 0)
					{
					const WMPGPostMortemLineup& lineup = analysis->optimal[static_cast<std::size_t>(best)];
					ImGui::TableSetColumnIndex(10); ImGui::Text("%s : %d - %d (%.2f)", lineup.composition.c_str(), lineup.score.goalsFor, lineup.score.goalsAgainst, lineup.score.average);
					ImGui::TableSetColumnIndex(11); ImGui::TextColored(PointsColor(lineup.score.points), "%d", lineup.score.points);
					if (analysis->recommended) { ImGui::TableSetColumnIndex(12); ExpectationCell(lineup); }
					}
				}
			else if (match->serverHomeScore && match->serverAwayScore)
				{
				const int goalsFor = home ? *match->serverHomeScore : *match->serverAwayScore;
				const int goalsAgainst = home ? *match->serverAwayScore : *match->serverHomeScore;
				ImGui::TableSetColumnIndex(3); ImGui::Text("%d - %d", goalsFor, goalsAgainst);
				ImGui::TableSetColumnIndex(10); ImGui::TextDisabled("...");
				}

			ImGui::PopID();
			}

		ImGui::EndTable();
		}

	if (!data.warnings.empty() && ImGui::CollapsingHeader(("Avertissements (" + std::to_string(data.warnings.size()) + ")###Warnings").c_str()))
		for (const std::string& warning : data.warnings)
			ImGui::BulletText("%s", warning.c_str());

	if (selectedAnalysis)
		DrawSelectedLineups(data, *selectedAnalysis);
	}

// Sous le tableau : compo reelle, meilleure compo optimale et compo de l'optimiseur de la journee
// selectionnee, cote a cote si la place le permet (meme affichage que Post mortem - Match).
void WMPGPostMortemPanel::DrawSelectedLineups(const WMPGPostMortemData& data, const WMPGPostMortemAnalysis& analysis)
	{
	const WMPGPostMortemGameweek& gameweek = data.gameweeks[static_cast<std::size_t>(m_state.selectedGameweek)];
	const int best = BestOptimal(analysis);

	struct Column { const char* title; const WMPGPostMortemLineup* lineup; const char* missing; };
	const Column columns[] = {
		{ "Compo reelle", &analysis.real, nullptr },
		{ "Compo optimale", best >= 0 ? &analysis.optimal[static_cast<std::size_t>(best)] : nullptr, "Aucune compo optimale." },
		{ "Compo de l'optimiseur", analysis.recommended ? &*analysis.recommended : nullptr,
			!m_state.GetOptions().compareOptimizer ? "Coche \"Comparer a l'optimiseur de compo\" pour la calculer."
			: m_state.IsAnalysing() ? "Calcul en cours..." : "Indisponible pour cette journee." },
	};

	ImGui::Separator();
	ImGui::Text("%s %d (J%d du championnat) contre %s", data.tournament ? "Tour" : "Journee", gameweek.gameweek, gameweek.realGameweek,
		data.TeamName(analysis.opponentId).c_str());

	if (!ImGui::BeginChild("##SelectedLineups", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
		ImGui::EndChild();
		return;
		}

	auto drawColumn = [&](int index)
		{
		const Column& column = columns[index];
		ImGui::PushID(index);
		if (column.lineup)
			{
			ImGui::TextColored(PointsColor(column.lineup->score.points), "%s (%s) : %d pt(s)", column.title, column.lineup->composition.c_str(), column.lineup->score.points);
			if (const auto& e = column.lineup->expected)
				{
				ImGui::Text("Esperance avant match : %.2f pts (V %.0f %%, N %.0f %%, D %.0f %%) - chance %+.2f",
					e->expectedPoints, 100.0 * e->win, 100.0 * e->draw, 100.0 * e->loss, column.lineup->score.points - e->expectedPoints);
				ForecastTooltip(*column.lineup);
				}
			DrawLineupDetail(*column.lineup, data, gameweek, m_state.app, 1.3f);
			}
		else
			{
			ImGui::TextUnformatted(column.title);
			ImGui::TextDisabled("%s", column.missing);
			}
		ImGui::PopID();
		};

	if (ImGui::GetContentRegionAvail().x >= 3.0f * 420.0f
		&& ImGui::BeginTable("##SelectedLineupsColumns", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV))
		{
		ImGui::TableNextRow();
		for (int i = 0; i < 3; ++i)
			{
			ImGui::TableSetColumnIndex(i);
			drawColumn(i);
			}
		ImGui::EndTable();
		}
	else
		for (int i = 0; i < 3; ++i)
			{
			if (i > 0) ImGui::Separator();
			drawColumn(i);
			}

	ImGui::EndChild();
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
		if (ImGui::Selectable(LineupLabel(analysis->real).c_str(), lineup.real)) m_state.selectedLineup = REAL_LINEUP;
		if (analysis->recommended && ImGui::Selectable(LineupLabel(*analysis->recommended).c_str(), lineup.recommended)) m_state.selectedLineup = RECOMMENDED_LINEUP;
		for (std::size_t i = 0; i < analysis->optimal.size(); ++i)
			if (ImGui::Selectable(LineupLabel(analysis->optimal[i]).c_str(), &lineup == &analysis->optimal[i]))
				m_state.selectedLineup = static_cast<int>(i);
		ImGui::EndCombo();
		}

	ImGui::Text("%s %d (J%d du championnat)", data.tournament ? "Tour" : "Journee", gameweek.gameweek, gameweek.realGameweek);
	DrawLineupDetail(lineup, data, gameweek, m_state.app, 1.6f);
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
	ImGui::TextDisabled("Compo optimale : meilleur differentiel de buts contre l'adversaire reel, puis meilleure moyenne d'equipe. * : la meilleure. Clic : detail dans Post mortem - Match.");

	const auto lineups = Lineups(*analysis);
	const WMPGPostMortemLineup* shown = SelectedLineup(*analysis, m_state.selectedLineup);
	const WMPGPostMortemLineup* bestLineup = best >= 0 ? &analysis->optimal[static_cast<std::size_t>(best)] : nullptr;

	auto select = [&](std::size_t row) { m_state.selectedLineup = lineups[row].second; };
	auto selected = [&](std::size_t row) { return lineups[row].first == shown; };

	if (analysis->recommended)
		{
		const WMPGPostMortemLineup& recommended = *analysis->recommended;
		const int gap = bestLineup ? bestLineup->score.points - recommended.score.points : 0;
		ImGui::Text("Optimiseur : %d pt(s) sur %d possible(s)%s, compo reelle : %d pt(s).", recommended.score.points, bestLineup ? bestLineup->score.points : 0,
			gap > 0 ? (" (" + std::to_string(gap) + " de moins que l'optimal)").c_str() : "", analysis->real.score.points);
		if (recommended.expected && analysis->real.expected)
			{
			char best[64] = "";
			if (bestLineup && bestLineup->expected)
				std::snprintf(best, sizeof(best), ", meilleure compo a posteriori %.2f", bestLineup->expected->expectedPoints);
			ImGui::Text("Avant match : optimiseur %.2f pts attendus, compo reelle %.2f (decision : %+.2f pour l'optimiseur)%s.",
				recommended.expected->expectedPoints, analysis->real.expected->expectedPoints,
				recommended.expected->expectedPoints - analysis->real.expected->expectedPoints, best);
			}
		}

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;

	if (ImGui::BeginTable("##Lineups", 8, flags))
		{
		ImGui::TableSetupColumn("Compo");
		ImGui::TableSetupColumn("Score");
		ImGui::TableSetupColumn("Diff");
		ImGui::TableSetupColumn("Moyenne");
		ImGui::TableSetupColumn("Pts");
		ImGui::TableSetupColumn("Esperance");
		ImGui::TableSetupColumn("Chance");
		ImGui::TableSetupColumn("Titulaires", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();

		for (std::size_t row = 0; row < lineups.size(); ++row)
			{
			const WMPGPostMortemLineup& lineup = *lineups[row].first;
			ImGui::TableNextRow();
			ImGui::PushID(static_cast<int>(row));

			ImGui::TableSetColumnIndex(0);
			std::string label = ShortLabel(lineup);
			if (&lineup == bestLineup) label += " *";
			if (!lineup.complete) label += " (Rotaldo)";
			if (ImGui::Selectable(label.c_str(), selected(row), ImGuiSelectableFlags_SpanAllColumns)) select(row);

			ImGui::TableSetColumnIndex(1); ImGui::Text("%d - %d", lineup.score.goalsFor, lineup.score.goalsAgainst);
			ImGui::TableSetColumnIndex(2); ImGui::Text("%+d", lineup.score.goalsFor - lineup.score.goalsAgainst);
			ImGui::TableSetColumnIndex(3); ImGui::Text("%.2f", lineup.score.average);
			ImGui::TableSetColumnIndex(4); ImGui::TextColored(PointsColor(lineup.score.points), "%d", lineup.score.points);
			ImGui::TableSetColumnIndex(5); ExpectationCell(lineup);
			ImGui::TableSetColumnIndex(6);
			if (lineup.expected) ImGui::Text("%+.2f", lineup.score.points - lineup.expected->expectedPoints);
			else ImGui::TextDisabled("-");
			ImGui::TableSetColumnIndex(7); ImGui::TextUnformatted(StartersText(lineup).c_str());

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
			const WMPGPostMortemLineup& lineup = *lineups[row].first;
			ImGui::TableNextRow();
			ImGui::PushID(static_cast<int>(row));

			ImGui::TableSetColumnIndex(0);
			if (ImGui::Selectable(ShortLabel(lineup).c_str(), selected(row), ImGuiSelectableFlags_SpanAllColumns)) select(row);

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
	bool withOptimizer = false;
	for (const auto& analysis : m_state.GetAnalyses())
		{
		if (!analysis) continue;
		analysed++;
		withOptimizer |= analysis->recommended.has_value();
		for (const WMPGPostMortemLineup& lineup : analysis->optimal)
			if (std::find(compositions.begin(), compositions.end(), lineup.composition) == compositions.end())
				compositions.push_back(lineup.composition);
		}

	ImGui::SameLine();
	ImGui::TextDisabled("%d journee(s) analysee(s)%s", analysed, m_state.IsAnalysing() ? " (analyse en cours)" : "");
	if (analysed == 0) return;

	const bool all = m_state.compareWithAll;
	struct Row { std::string label; bool formation = false; Totals totals; std::vector<std::optional<double>> points; };
	std::vector<Row> rows;
	rows.push_back({ "Compo reelle" });
	const std::size_t optimizerRow = withOptimizer ? rows.size() : SIZE_MAX;
	if (withOptimizer) rows.push_back({ "Compo de l'optimiseur" });
	const std::size_t bestOfRow = rows.size();
	rows.push_back({ "Meilleure formation (a posteriori)" });
	const std::size_t beforeRow = rows.size();
	if (withOptimizer)
		for (const auto& formation : compositions) rows.push_back({ "Avant match sans bonus " + formation });
	const std::size_t firstFormation = rows.size();
	for (const std::string& composition : compositions) rows.push_back({ "Optimale " + composition, true });

	// Comparaison sur les journees ou l'optimiseur a ete calcule.
	Totals realWithOptimizer, optimizerTotals, bestWithOptimizer;
	// Esperances avant match (contre l'adversaire reel) et points obtenus sur les memes journees.
	struct Expectation { int gameweeks = 0; double expected = 0.0, points = 0.0; void Add(const WMPGPostMortemLineup& lineup)
		{ if (!lineup.expected) return; gameweeks++; expected += lineup.expected->expectedPoints; points += lineup.score.points; } };
	Expectation realExpected, optimizerExpected, bestExpected;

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
		const WMPGPostMortemLineup* bestLineup = best >= 0 ? &analysis->optimal[static_cast<std::size_t>(best)] : nullptr;
		if (withOptimizer) add(rows[optimizerRow], analysis->recommended ? &*analysis->recommended : nullptr);
		add(rows[bestOfRow], bestLineup);

		for (std::size_t c = 0; c < compositions.size(); ++c)
			{
			const WMPGPostMortemLineup* found = nullptr;
			for (const WMPGPostMortemLineup& lineup : analysis->optimal)
				if (lineup.composition == compositions[c]) found = &lineup;
			add(rows[firstFormation + c], found);
			if (withOptimizer)
				{
				found = nullptr;
				for (const auto& prior : analysis->beforeKickoff)
					if (prior.composition == compositions[c]) found = &prior;
				add(rows[beforeRow + c], found);
				}
			}

		if (analysis->recommended && bestLineup)
			{
			realWithOptimizer.Add(Scores(analysis->real, all));
			optimizerTotals.Add(Scores(*analysis->recommended, all));
			bestWithOptimizer.Add(Scores(*bestLineup, all));
			// Seulement les journees ou les trois esperances sont connues (comparables).
			if (analysis->real.expected && analysis->recommended->expected && bestLineup->expected)
				{
				realExpected.Add(analysis->real);
				optimizerExpected.Add(*analysis->recommended);
				bestExpected.Add(*bestLineup);
				}
			}
		}

	if (optimizerTotals.gameweeks > 0)
		{
		const double possible = bestWithOptimizer.points;
		auto share = [&](double points) { return possible > 0.0 ? 100.0 * points / possible : 0.0; };
		ImGui::Text("Sur %d journee(s) : optimiseur %.1f pts (%.0f %% de l'optimal), compo reelle %.1f pts (%.0f %%), optimal a posteriori %.1f pts.",
			optimizerTotals.gameweeks, optimizerTotals.points, share(optimizerTotals.points), realWithOptimizer.points, share(realWithOptimizer.points), possible);
		ImGui::TextDisabled("Ecart a l'optimal par match : optimiseur %.2f pt, compo reelle %.2f pt.",
			optimizerTotals.PerMatch(possible - optimizerTotals.points), realWithOptimizer.PerMatch(possible - realWithOptimizer.points));
		if (optimizerExpected.gameweeks > 0)
			{
			const double n = optimizerExpected.gameweeks;
			ImGui::Text("Avant match (infos de la veille, adversaire reel), sur %d journee(s) : esperance optimiseur %.2f pt/match, compo reelle %.2f, meilleure a posteriori %.2f.",
				optimizerExpected.gameweeks, optimizerExpected.expected / n, realExpected.expected / n, bestExpected.expected / n);
			ImGui::TextDisabled("Decision : %+.2f pt/match pour l'optimiseur. Chance (points obtenus - esperance) : optimiseur %+.2f, compo reelle %+.2f pt/match.",
				(optimizerExpected.expected - realExpected.expected) / n,
				(optimizerExpected.points - optimizerExpected.expected) / n, (realExpected.points - realExpected.expected) / n);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Esperance : points attendus de chaque compo, calcules par l'optimiseur avec ce qu'il savait la veille,\n"
					"sur les memes scenarios simules que sa recommandation.\n"
					"Decision > 0 : l'optimiseur avait la meilleure compo sur le papier. Chance > 0 : le match a rapporte plus que prevu.\n"
					"Compo reelle : compo d'origine (avant remplacements). Meilleure a posteriori : banc ajoute par l'optimiseur.");
			}
		}
	else if (m_state.GetOptions().compareOptimizer && m_state.IsAnalysing())
		ImGui::TextDisabled("Compo de l'optimiseur en cours de calcul...");

	// Meilleure formation fixe (points par match).
	std::size_t bestRow = firstFormation;
	for (std::size_t r = firstFormation; r < rows.size(); ++r)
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
			if (r == bestRow && rows[r].formation) ImGui::TextColored(COLOR_GOOD, "%s *", rows[r].label.c_str());
			else ImGui::Text("%s", rows[r].label.c_str());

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
				ImGui::Text("%s", rows[r].label.c_str());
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
