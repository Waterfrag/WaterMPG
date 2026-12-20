#include "WMPGLivePanel.h"

#include "WMPGApiDataProvider.h"
#include "WMPGAppState.h"
#include "WMPGCache.h"
#include "WMPGCorrections.h"
#include "WMPGMatchView.h"

#include <WUJson.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <vector>

namespace
	{
	const ImVec4 COLOR_WARNING(1.0f, 0.6f, 0.3f, 1.0f);
	const ImVec4 COLOR_BAD(1.0f, 0.4f, 0.4f, 1.0f);
	const ImVec4 COLOR_PENDING(0.6f, 0.6f, 0.7f, 1.0f);
	const ImVec4 COLOR_ESTIMATE(0.55f, 0.8f, 1.0f, 1.0f);   // Meme bleu que les estimations du tableau.
	const ImVec4 COLOR_MINE(1.0f, 0.85f, 0.4f, 1.0f);       // Notre equipe dans le tableau des matchs.

	// Liste des matchs relue du dashboard (nouvelle journee en direct, journee terminee).
	constexpr std::chrono::minutes DASHBOARD_PERIOD(5);

	// Heure locale (hh:mm:ss) de la derniere mise a jour affichee.
	std::string Now()
		{
		const std::time_t now = std::time(nullptr);
		std::tm local {};
		localtime_s(&local, &now);
		char buffer[16];
		std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
		return buffer;
		}

	template <typename T>
	bool Ready(const std::future<T>& future)
		{
		return future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
		}

	// Competition dont la journee est en direct d'apres le dashboard : ligue en saison (on y a une equipe)
	// ou tournoi en cours (l'equipe est retrouvee au chargement).
	bool IsLiveCompetition(const WMPGCompetition& competition)
		{
		if (!competition.isLive) return false;
		if (competition.type == WMPGCompetitionType::League)
			return competition.divisionStatus == 4 && !competition.divisionId.empty() && !competition.teamId.empty();
		return !competition.IsSimulatedTournament();
		}
	}

WMPGLivePanel::Entry::~Entry()
	{
	CancelPrediction();
	if (refresh.valid()) refresh.wait();   // Requete non annulable : on attend sa fin.
	}

void WMPGLivePanel::Entry::CancelPrediction()
	{
	if (predictionCancel) predictionCancel->store(true);
	if (predictionFuture.valid()) predictionFuture.wait();
	predictionFuture = {};
	predictionCancel.reset();
	}

std::string WMPGLivePanel::Entry::TeamName(const std::string& teamId) const
	{
	const WMPGMatchDay* day = Day();
	return day ? day->TeamName(teamId) : teamId;
	}

std::string WMPGLivePanel::Entry::Name(int player) const
	{
	if (player < 0 || player >= static_cast<int>(engineMatch.players.size())) return "Rotaldo";
	return engineMatch.players[player].name;
	}

WMPGLivePanel::WMPGLivePanel(WMPGAppState& state)
	: Water::WUIPanel("LivePanel", "Match en direct", false),
	m_state(state)
	{
	}

WMPGLivePanel::~WMPGLivePanel()
	{
	if (m_loadCancel) m_loadCancel->store(true);
	if (m_load.valid()) m_load.wait();
	if (m_dashboard.valid()) m_dashboard.wait();
	m_entries.clear();
	}

WMPGLivePanel::Entry* WMPGLivePanel::Selected()
	{
	for (const auto& entry : m_entries)
		if (entry->competition.id == m_selectedId)
			return entry.get();
	return m_entries.empty() ? nullptr : m_entries.front().get();
	}

// --- Liste des matchs en direct (dashboard) ---------------------------------------

void WMPGLivePanel::StartDashboard()
	{
	if (m_dashboard.valid() || !m_state.client.IsAuthenticated()) return;
	m_dashboardRequested = true;
	m_lastDashboard = std::chrono::steady_clock::now();

	// Copie : l'interface peut changer le token (reconnexion) pendant la requete.
	m_dashboard = std::async(std::launch::async, [client = m_state.client]() mutable
		{
		DashboardResult result;
		try
			{
			for (WMPGCompetition& competition : client.GetDashboard())
				if (IsLiveCompetition(competition))
					result.competitions.push_back(std::move(competition));
			}
		catch (const std::exception& exception)
			{
			result.error = exception.what();
			}
		return result;
		});
	}

// Les matchs deja suivis gardent leurs donnees ; ceux qui ne sont plus en direct disparaissent.
void WMPGLivePanel::PollDashboard()
	{
	if (!Ready(m_dashboard)) return;
	DashboardResult result = m_dashboard.get();
	m_dashboardError = result.error;
	if (!result.error.empty()) return;

	std::vector<std::unique_ptr<Entry>> entries;
	for (WMPGCompetition& competition : result.competitions)
		{
		auto existing = std::find_if(m_entries.begin(), m_entries.end(), [&](const auto& entry) { return entry && entry->competition.id == competition.id; });
		std::unique_ptr<Entry> entry;
		if (existing != m_entries.end()) entry = std::move(*existing);
		else entry = std::make_unique<Entry>();
		entry->competition = std::move(competition);
		entries.push_back(std::move(entry));
		}
	m_entries = std::move(entries);
	}

// --- Jeux de donnees des competitions ------------------------------------------------

// Competition deja chargee dans l'application : ses donnees (corrections comprises) sont reprises.
// Sinon chargement complet en arriere-plan, un a la fois, le match selectionne d'abord.
void WMPGLivePanel::StartLoads()
	{
	const bool activeReady = m_state.competition && m_state.engine.HasData() && !m_state.IsLoading();
	for (const auto& entry : m_entries)
		if (!entry->data && activeReady && entry->competition.id == m_state.competition->id)
			SetData(*entry, std::make_shared<const WMPGMercatoDataSet>(m_state.engine.GetDataSet()));

	if (m_load.valid()) return;

	Entry* next = nullptr;
	auto candidate = [&](Entry* entry)
		{
		if (!entry || entry->data || entry->loading || !entry->loadError.empty()) return false;
		// Meme competition en cours de chargement dans l'application : on attend ses donnees.
		if (m_state.IsLoading() && m_state.competition && m_state.competition->id == entry->competition.id) return false;
		return true;
		};
	if (candidate(Selected())) next = Selected();
	for (const auto& entry : m_entries)
		if (!next && candidate(entry.get())) next = entry.get();
	if (!next) return;

	next->loading = true;
	auto cancel = std::make_shared<std::atomic<bool>>(false);
	m_loadCancel = cancel;
	const WMPGClient client = m_state.client;
	const std::filesystem::path cacheDirectory = m_state.GetDataDirectory() / "cache";
	m_load = std::async(std::launch::async, [client, cacheDirectory, competition = next->competition, cancel]()
		{
		LoadResult result;
		result.competitionId = competition.id;
		try
			{
			WMPGLoadOptions options;
			options.cancelRequested = cancel.get();
			WMPGApiDataProvider provider(client, WMPGCache(cacheDirectory));
			auto data = std::make_shared<WMPGMercatoDataSet>(provider.Load(competition, options, [](const std::string&, float) {}));

			// Corrections manuelles du championnat, comme pour un chargement de l'application.
			WMPGCorrectionSet corrections;
			if (corrections.Load(std::atoi(data->league.championshipId.c_str())))
				WMPGApplyCorrections(corrections, WMPGCorrectionGameweek(*data), data->players);

			result.data = std::move(data);
			}
		catch (const std::exception& exception)
			{
			result.error = exception.what();
			}
		return result;
		});
	}

void WMPGLivePanel::PollLoad()
	{
	if (!Ready(m_load)) return;
	LoadResult result = m_load.get();
	m_loadCancel.reset();

	for (const auto& entry : m_entries)
		if (entry->competition.id == result.competitionId)
			{
			entry->loading = false;
			if (entry->data) return;     // Donnees de l'application reprises entre-temps.
			if (result.data) SetData(*entry, std::move(result.data));
			else entry->loadError = result.error.empty() ? "Chargement impossible." : result.error;
			return;
			}
	}

// Nouvelles donnees : nouvelles previsions, et match du direct tel que charge.
void WMPGLivePanel::SetData(Entry& entry, std::shared_ptr<const WMPGMercatoDataSet> data)
	{
	entry.CancelPrediction();
	entry.data = std::move(data);
	entry.loadError.clear();
	entry.forecast.reset();
	entry.prediction.reset();
	entry.predictionDirty = false;
	entry.estimated.reset();
	entry.error.clear();

	const WMPGMatchDay* day = entry.Day();
	if (day && day->liveMatch)
		{
		SetMatch(entry, *day->liveMatch);
		entry.lastUpdate = Now();
		entry.lastRefresh = std::chrono::steady_clock::now();
		}
	else
		entry.match.reset();
	}

// --- Match du direct ------------------------------------------------------------------

// Rejoue le match avec le moteur MPG (score, bonus, remplacements, buts MPG).
void WMPGLivePanel::SetMatch(Entry& entry, WMPGDivisionMatch match)
	{
	entry.match = std::move(match);

	// Match valide : compo finale renvoyee par MPG (remplacements deja faits).
	entry.engineMatch = entry.match->status == WMPGDivisionMatchStatus::Finished ? WMPGFinalLineupMatch(*entry.match) : entry.match->match;
	entry.result = m_engine.Play(entry.engineMatch, true);

	// Match valide : le score est definitif, pas de prediction.
	entry.predictionDirty = entry.Open();
	if (!entry.predictionDirty) entry.prediction.reset();
	UpdateEstimate(entry);
	}

// Match en cours : moteur joue avec les notes reelles connues et, pour les joueurs en attente, leur note
// estimee (absent si P(jouer) < 50 %). Evenements compris : le deroulement affiche ce calcul.
void WMPGLivePanel::UpdateEstimate(Entry& entry)
	{
	entry.estimated.reset();
	const std::size_t count = entry.engineMatch.players.size();
	if (entry.Open() && entry.prediction && entry.prediction->valid && entry.prediction->realRating.size() == count && entry.prediction->playProbability.size() == count)
		entry.estimated = m_engine.Play(WMPGEstimatedLiveMatch(entry.engineMatch, *entry.prediction), true);
	}

void WMPGLivePanel::StartRefresh(Entry& entry)
	{
	if (!entry.match || entry.refresh.valid()) return;

	// Copie : l'interface peut changer le token (reconnexion) pendant la requete.
	const WMPGClient client = m_state.client;
	const std::string id = entry.match->id;
	const WMPGTieBreak tieBreak = entry.match->match.tieBreak;
	const int gameweek = entry.match->divisionGameweek;

	entry.lastRefresh = std::chrono::steady_clock::now();
	// Le detail renvoye par l'API ne porte ni la regle d'egalite de la ligue ni toujours la
	// journee : reprises du match courant.
	entry.refresh = std::async(std::launch::async, [client, id, tieBreak, gameweek]()
		{
		Fetched fetched;
		try
			{
			WMPGDivisionMatch match = WMPGParseDivisionMatch(Water::WUJson::Parse(client.GetAuthenticated((id.rfind("mpg_tournament_match", 0) == 0 ? "/tournament-match/" : "/division-match/") + id)));
			match.match.tieBreak = tieBreak;
			if (match.divisionGameweek == 0) match.divisionGameweek = gameweek;
			fetched.match = std::move(match);
			}
		catch (const std::exception& exception)
			{
			fetched.error = exception.what();
			}
		return fetched;
		});
	}

void WMPGLivePanel::PollRefresh(Entry& entry)
	{
	if (!Ready(entry.refresh)) return;
	Fetched fetched = entry.refresh.get();

	// Donnees rechargees pendant la requete : le resultat peut concerner un autre match.
	if (fetched.match && (!entry.match || fetched.match->id != entry.match->id))
		return;

	if (fetched.match)
		{
		SetMatch(entry, std::move(*fetched.match));
		entry.lastUpdate = Now();
		entry.error.clear();
		}
	else
		entry.error = fetched.error;
	}

// --- Prediction ---------------------------------------------------------------------

// Premier calcul du match : previsions des joueurs et scenarios (PrepareLive) a partir du jeu de donnees
// de la competition ; ils sont ensuite gardes tels quels, chaque mise a jour du direct ne refait que
// PredictLive (remplacement de ce qui est connu). L'optimiseur n'est pas copie : meme reserve que la
// preparation sur ses reglages.
void WMPGLivePanel::StartPrediction(Entry& entry)
	{
	if (!entry.match || entry.predictionFuture.valid() || !entry.predictionDirty || !entry.Day()) return;

	const WMPGLineupOptimizer& optimizer = m_state.engine.GetLineupOptimizers().Selected();
	if (!optimizer.PredictsLive()) return;
	entry.predictionDirty = false;

	std::shared_ptr<const WMPGLiveForecast> forecast = entry.forecast;
	std::shared_ptr<const WMPGMercatoDataSet> data = forecast ? nullptr : entry.data;

	auto cancel = std::make_shared<std::atomic<bool>>(false);
	entry.predictionCancel = cancel;
	const WMPGLineupOptimizer* model = &optimizer;
	const int realGameweek = entry.match->realGameweek;
	entry.predictionFuture = std::async(std::launch::async, [forecast, data, cancel, model, match = entry.match->match, realGameweek]()
		{
		PredictionResult result;
		result.forecast = forecast;
		try
			{
			if (!result.forecast)
				result.forecast = model->PrepareLive({ *data, *data->matchDay, match, realGameweek, cancel.get() });
			if (result.forecast)
				result.prediction = WMPGLineupOptimizer::PredictLive(*result.forecast, match, cancel.get());
			}
		catch (const std::exception& exception)
			{
			result.prediction.message = std::string("Prediction impossible : ") + exception.what();
			}
		return result;
		});
	}

void WMPGLivePanel::PollPrediction(Entry& entry)
	{
	if (!Ready(entry.predictionFuture)) return;
	PredictionResult result = entry.predictionFuture.get();
	entry.predictionCancel.reset();
	if (!entry.match) return;
	if (result.forecast) entry.forecast = std::move(result.forecast);
	if (result.prediction.valid || !result.prediction.message.empty())
		{
		entry.prediction = std::move(result.prediction);
		UpdateEstimate(entry);
		}
	}

// --- Affichage ----------------------------------------------------------------------

void WMPGLivePanel::DrawContent()
	{
	PollDashboard();
	PollLoad();
	for (const auto& entry : m_entries)
		{
		PollRefresh(*entry);
		PollPrediction(*entry);
		}

	if (!m_state.client.IsAuthenticated())
		{
		ImGui::TextDisabled("Connexion MPG requise.");
		return;
		}

	// Comme le rafraichissement automatique, la liste n'est lue que quand l'onglet est visible.
	if (!m_dashboardRequested) StartDashboard();

	// Competition rechargee dans l'application : son match en direct reprend les nouvelles donnees.
	if (m_generation != m_state.dataGeneration)
		{
		m_generation = m_state.dataGeneration;
		if (m_state.competition && m_state.engine.HasData())
			for (const auto& entry : m_entries)
				if (entry->competition.id == m_state.competition->id)
					SetData(*entry, std::make_shared<const WMPGMercatoDataSet>(m_state.engine.GetDataSet()));
		}

	StartLoads();
	// Predictions de tous les matchs en cours (chances de victoire du tableau).
	for (const auto& entry : m_entries)
		if (entry->Open()) StartPrediction(*entry);

	// Rafraichissement : liste des matchs (dashboard) et detail de chaque match en cours.
	const bool busy = m_dashboard.valid() || std::any_of(m_entries.begin(), m_entries.end(), [](const auto& entry) { return entry->refresh.valid(); });
	ImGui::BeginDisabled(busy);
	if (ImGui::Button("Rafraichir"))
		{
		StartDashboard();
		for (const auto& entry : m_entries)
			{
			if (!entry->loadError.empty()) entry->loadError.clear();   // Nouvel essai de chargement.
			StartRefresh(*entry);
			}
		}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::Checkbox("Auto", &m_autoRefresh);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(80.0f);
	ImGui::InputInt("s##RefreshSeconds", &m_refreshSeconds, 0);
	m_refreshSeconds = std::max(15, m_refreshSeconds);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Detail des matchs en cours relu toutes les s secondes ; liste des matchs (dashboard) toutes les 5 minutes.");

	const auto now = std::chrono::steady_clock::now();
	if (m_autoRefresh)
		{
		if (now - m_lastDashboard > DASHBOARD_PERIOD) StartDashboard();
		for (const auto& entry : m_entries)
			if (entry->Open() && now - entry->lastRefresh > std::chrono::seconds(m_refreshSeconds))
				StartRefresh(*entry);
		}

	ImGui::SameLine();
	if (m_dashboard.valid()) ImGui::TextDisabled("Recherche des matchs en cours...");
	else if (m_load.valid())
		{
		for (const auto& entry : m_entries)
			if (entry->loading) ImGui::TextDisabled("Chargement de %s...", entry->competition.name.c_str());
		}
	if (!m_dashboardError.empty())
		ImGui::TextColored(COLOR_BAD, "Liste des matchs : %s", m_dashboardError.c_str());

	if (m_entries.empty())
		{
		if (!m_dashboard.valid()) ImGui::TextDisabled("Aucun match en cours dans les ligues et tournois du compte.");
		return;
		}

	DrawTable();

	Entry* entry = Selected();
	if (!entry) return;
	ImGui::Separator();
	DrawDetail(*entry);
	}

namespace
	{
	// Buts reels connus (CSC compris) en blanc ; en bleu entre parentheses, buts MPG du calcul avec les
	// notes reelles et les notes estimees des joueurs en attente. Sans estimation : score calcule.
	void DrawScoreValue(const WMPGMatchResult& result, const WMPGMatchResult* estimated, const char* separator)
		{
		if (!estimated)
			{
			ImGui::Text("%d%s%d", result.home.score, separator, result.away.score);
			return;
			}
		ImGui::Text("%d", result.home.score - result.home.mpgGoals);
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::TextColored(COLOR_ESTIMATE, "(+%d)", estimated->home.mpgGoals);
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::Text("%s%d", separator, result.away.score - result.away.mpgGoals);
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::TextColored(COLOR_ESTIMATE, "(+%d)", estimated->away.mpgGoals);
		}
	}

void WMPGLivePanel::DrawTable()
	{
	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	if (!ImGui::BeginTable("##LiveMatches", 9, flags))
		return;

	ImGui::TableSetupColumn("Competition");
	ImGui::TableSetupColumn("J.");
	ImGui::TableSetupColumn("Domicile", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Score");
	ImGui::TableSetupColumn("Exterieur", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Victoire");
	ImGui::TableSetupColumn("Nul");
	ImGui::TableSetupColumn("Defaite");
	ImGui::TableSetupColumn("Etat", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableHeadersRow();

	const Entry* selected = Selected();
	for (const auto& pointer : m_entries)
		{
		Entry& entry = *pointer;
		ImGui::TableNextRow();
		ImGui::PushID(entry.competition.id.c_str());

		ImGui::TableSetColumnIndex(0);
		if (ImGui::Selectable(entry.competition.name.c_str(), &entry == selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
			m_selectedId = entry.competition.id;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", entry.competition.type == WMPGCompetitionType::Tournament ? "Tournoi" : "Ligue");

		const WMPGMatchDay* day = entry.Day();
		if (entry.match && day)
			{
			const bool mineHome = entry.engineMatch.home.teamId == day->myTeamId;

			ImGui::TableSetColumnIndex(1);
			ImGui::Text("%d", entry.match->divisionGameweek);

			ImGui::TableSetColumnIndex(2);
			const std::string home = entry.TeamName(entry.engineMatch.home.teamId);
			if (mineHome) ImGui::TextColored(COLOR_MINE, "%s", home.c_str());
			else ImGui::TextUnformatted(home.c_str());

			ImGui::TableSetColumnIndex(3);
			DrawScoreValue(entry.result, entry.estimated ? &*entry.estimated : nullptr, " - ");

			ImGui::TableSetColumnIndex(4);
			const std::string away = entry.TeamName(entry.engineMatch.away.teamId);
			if (!mineHome) ImGui::TextColored(COLOR_MINE, "%s", away.c_str());
			else ImGui::TextUnformatted(away.c_str());

			// Chances de notre equipe : prediction pendant le match, resultat une fois valide.
			double chances[3] = { -1.0, -1.0, -1.0 };
			if (!entry.Open())
				{
				const int mine = mineHome ? entry.result.home.score : entry.result.away.score;
				const int theirs = mineHome ? entry.result.away.score : entry.result.home.score;
				chances[0] = mine > theirs ? 1.0 : 0.0;
				chances[1] = mine == theirs ? 1.0 : 0.0;
				chances[2] = mine < theirs ? 1.0 : 0.0;
				}
			else if (entry.prediction && entry.prediction->valid)
				{
				chances[0] = mineHome ? entry.prediction->homeWin : entry.prediction->awayWin;
				chances[1] = entry.prediction->draw;
				chances[2] = mineHome ? entry.prediction->awayWin : entry.prediction->homeWin;
				}
			for (int i = 0; i < 3; ++i)
				{
				ImGui::TableSetColumnIndex(5 + i);
				if (chances[i] >= 0.0) ImGui::Text("%.0f %%", 100.0 * chances[i]);
				else ImGui::TextDisabled("...");
				}

			ImGui::TableSetColumnIndex(8);
			const int pending = entry.result.home.pendingPlayers + entry.result.away.pendingPlayers;
			const char* status = entry.match->status == WMPGDivisionMatchStatus::Finished ? "Termine"
				: entry.match->status == WMPGDivisionMatchStatus::Live ? "En cours" : "A venir";
			std::string text = status;
			if (pending > 0) text += ", " + std::to_string(pending) + " en attente";
			if (entry.refresh.valid()) text += " - mise a jour...";
			else if (!entry.lastUpdate.empty()) text += " - " + entry.lastUpdate;
			if (!entry.error.empty()) ImGui::TextColored(COLOR_BAD, "%s (erreur)", text.c_str());
			else ImGui::TextDisabled("%s", text.c_str());
			if (!entry.error.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry.error.c_str());
			}
		else
			{
			ImGui::TableSetColumnIndex(8);
			if (entry.loading) ImGui::TextDisabled("Chargement des donnees...");
			else if (!entry.loadError.empty())
				{
				ImGui::TextColored(COLOR_BAD, "Chargement impossible");
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry.loadError.c_str());
				}
			else if (entry.data)
				{
				const std::string& reason = entry.data->matchDayMissingReason;
				ImGui::TextDisabled("%s", reason.empty() ? "Pas de match en cours" : reason.c_str());
				}
			else ImGui::TextDisabled("En attente de chargement");
			}

		ImGui::PopID();
		}

	ImGui::EndTable();
	}

void WMPGLivePanel::DrawDetail(Entry& entry)
	{
	ImGui::Text("%s", entry.competition.name.c_str());
	if (!entry.match || !entry.Day())
		{
		ImGui::TextDisabled("%s", entry.loading ? "Chargement des donnees de la competition..." : "Aucun match en cours pour cette competition.");
		return;
		}

	ImGui::SameLine();
	if (entry.refresh.valid()) ImGui::TextDisabled("- mise a jour...");
	else if (!entry.lastUpdate.empty()) ImGui::TextDisabled("- donnees de %s", entry.lastUpdate.c_str());
	if (!entry.error.empty())
		ImGui::TextColored(COLOR_BAD, "%s", entry.error.c_str());

	DrawScore(entry);
	if (entry.Open())
		DrawPrediction(entry);

	ImGui::Separator();

	const float width = ImGui::GetContentRegionAvail().x;
	const bool sideBySide = width > 1100.0f;

	if (sideBySide && ImGui::BeginTable("##Teams", 2, ImGuiTableFlags_SizingStretchSame))
		{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		DrawTeam(entry, "##Home", true);
		ImGui::TableSetColumnIndex(1);
		DrawTeam(entry, "##Away", false);
		ImGui::EndTable();
		}
	else
		{
		DrawTeam(entry, "##Home", true);
		ImGui::Spacing();
		DrawTeam(entry, "##Away", false);
		}

	if (ImGui::CollapsingHeader("Deroulement", ImGuiTreeNodeFlags_DefaultOpen))
		{
		// Match en cours : meme calcul que le score entre parentheses et la colonne But MPG.
		const WMPGMatchResult& shown = entry.estimated ? *entry.estimated : entry.result;
		if (entry.estimated)
			ImGui::TextColored(COLOR_ESTIMATE, "Avec les notes reelles et, pour les joueurs en attente, leur note estimee (absent si P(jouer) < 50 %%).");
		const std::string home = entry.TeamName(entry.engineMatch.home.teamId);
		const std::string away = entry.TeamName(entry.engineMatch.away.teamId);
		for (const std::string& event : shown.home.events) ImGui::BulletText("[%s] %s", home.c_str(), event.c_str());
		for (const std::string& event : shown.away.events) ImGui::BulletText("[%s] %s", away.c_str(), event.c_str());
		}

	if (!entry.match->realMatchPeriods.empty() && ImGui::CollapsingHeader("Matchs reels"))
		{
		int done = 0;
		for (const auto& [id, period] : entry.match->realMatchPeriods)
			if (period == "fullTime" || period == "finished" || period == "ended" || period == "afterPenalties")
				done++;
		ImGui::Text("%d / %d matchs termines", done, static_cast<int>(entry.match->realMatchPeriods.size()));
		}
	}

void WMPGLivePanel::DrawScore(Entry& entry)
	{
	const std::string home = entry.TeamName(entry.engineMatch.home.teamId);
	const std::string away = entry.TeamName(entry.engineMatch.away.teamId);
	const WMPGDivisionMatch& match = *entry.match;

	const char* status = match.status == WMPGDivisionMatchStatus::Finished ? "Termine"
		: match.status == WMPGDivisionMatchStatus::Live ? "En cours" : "A venir";
	ImGui::Text("J%d - %s", match.divisionGameweek, status);

	const int pending = entry.result.home.pendingPlayers + entry.result.away.pendingPlayers;

	ImGui::SetWindowFontScale(1.6f);
	ImGui::Text("%s ", home.c_str());
	ImGui::SameLine(0.0f, 4.0f);
	DrawScoreValue(entry.result, entry.estimated ? &*entry.estimated : nullptr, "  -  ");
	ImGui::SameLine();
	ImGui::Text(" %s", away.c_str());
	ImGui::SetWindowFontScale(1.0f);

	if (entry.estimated)
		{
		std::string scorers;
		for (const WMPGTeamResult* team : { &entry.estimated->home, &entry.estimated->away })
			for (const WMPGLineupEntry& lineupEntry : team->lineup)
				if (lineupEntry.mpgGoal && !lineupEntry.mpgGoalCanceled && lineupEntry.player >= 0)
					scorers += (scorers.empty() ? "" : ", ") + entry.Name(lineupEntry.player);
		ImGui::TextDisabled("En blanc : buts reels connus (CSC et Rotaldos compris). En bleu : buts MPG avec les notes reelles et, pour les joueurs en attente, leur note estimee%s%s.",
			scorers.empty() ? "" : " - ", scorers.c_str());
		}

	if (pending > 0)
		ImGui::TextColored(COLOR_PENDING, "Score provisoire : %d joueur(s) sans note pour l'instant (leur match n'est pas termine ou pas commence).", pending);

	if (match.serverHomeScore && match.serverAwayScore && match.status != WMPGDivisionMatchStatus::Finished)
		ImGui::TextDisabled("Score affiche par MPG en direct : %d - %d (buts reels des titulaires seulement, avant remplacements et buts MPG)",
			*match.serverHomeScore, *match.serverAwayScore);
	else if (match.serverHomeScore && match.serverAwayScore)
		{
		const bool same = *match.serverHomeScore == entry.result.home.score && *match.serverAwayScore == entry.result.away.score;
		if (same) ImGui::TextDisabled("Score MPG officiel : %d - %d", *match.serverHomeScore, *match.serverAwayScore);
		else ImGui::TextColored(COLOR_WARNING, "Score MPG officiel : %d - %d (different du calcul)", *match.serverHomeScore, *match.serverAwayScore);
		}
	}

void WMPGLivePanel::DrawPrediction(Entry& entry)
	{
	if (!m_state.engine.GetLineupOptimizers().Selected().PredictsLive())
		{
		ImGui::TextDisabled("Prediction : l'optimiseur de compo selectionne ne sait pas predire un match en cours.");
		return;
		}
	if (!entry.prediction)
		{
		ImGui::TextDisabled("Prediction en cours de calcul...");
		return;
		}

	const WMPGLivePrediction& prediction = *entry.prediction;
	if (!prediction.message.empty())
		ImGui::TextColored(prediction.valid ? COLOR_PENDING : COLOR_BAD, "%s", prediction.message.c_str());
	if (!prediction.valid) return;

	const std::string home = entry.TeamName(entry.engineMatch.home.teamId);
	const std::string away = entry.TeamName(entry.engineMatch.away.teamId);

	ImGui::Text("Prediction : %s  %.1f - %.1f  %s", home.c_str(), prediction.homeGoals, prediction.awayGoals, away.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("(dont buts MPG %.1f / %.1f ; %d simulations%s)", prediction.homeMpgGoals, prediction.awayMpgGoals, prediction.simulations,
		entry.predictionFuture.valid() ? ", mise a jour..." : "");
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Notes et buts connus pris tels quels (match reel termine).\n"
			"Match reel en cours : note provisoire et buts deja marques, plus des buts tires selon les buts attendus du joueur sur le temps restant.\n"
			"Joueur sans note dont le match est en cours : entre en jeu avec la probabilite prevue x temps restant.\n"
			"Match reel a venir : note et buts attendus (modele de l'optimiseur de compo).\n"
			"Remplacements, bonus et buts MPG : moteur de match MPG.");

	ImGui::Text("%s %.0f %%   Nul %.0f %%   %s %.0f %%", home.c_str(), 100.0 * prediction.homeWin, 100.0 * prediction.draw, away.c_str(), 100.0 * prediction.awayWin);

	std::string scores;
	for (const WMPGLivePrediction::Score& score : prediction.scores)
		{
		char buffer[48];
		std::snprintf(buffer, sizeof(buffer), "%s%d-%d (%.0f %%)", scores.empty() ? "" : ", ", score.home, score.away, 100.0 * score.probability);
		scores += buffer;
		}
	ImGui::TextDisabled("Scores probables : %s", scores.c_str());

	// Buteurs MPG probables (joueurs sur le terrain dans au moins 5 % des simulations avec un but MPG).
	struct Scorer { int player; double probability; };
	std::vector<Scorer> scorers;
	for (const auto& side : prediction.players)
		for (std::size_t i = 0; i < side.size(); ++i)
			if (side[i].mpgGoal >= 0.05) scorers.push_back({ static_cast<int>(i), side[i].mpgGoal });
	std::sort(scorers.begin(), scorers.end(), [](const Scorer& a, const Scorer& b) { return a.probability > b.probability; });
	if (!scorers.empty())
		{
		std::string text;
		for (const Scorer& scorer : scorers)
			{
			char buffer[96];
			std::snprintf(buffer, sizeof(buffer), "%s%s %.0f %%", text.empty() ? "" : ", ", entry.Name(scorer.player).c_str(), 100.0 * scorer.probability);
			text += buffer;
			}
		ImGui::TextWrapped("Buts MPG probables : %s", text.c_str());
		}
	}

void WMPGLivePanel::DrawTeam(Entry& entry, const char* id, bool home)
	{
	// Estimations seulement pendant le match (indices des joueurs = ceux du match en direct).
	const bool live = entry.Open();
	WMPGDrawMatchTeam(id, home ? entry.result.home : entry.result.away, home ? entry.engineMatch.home : entry.engineMatch.away, entry.engineMatch,
		entry.TeamName(home ? entry.engineMatch.home.teamId : entry.engineMatch.away.teamId), m_state,
		live && entry.prediction ? &*entry.prediction : nullptr, live && entry.estimated ? &*entry.estimated : nullptr, &m_engine.GetRules());
	}
