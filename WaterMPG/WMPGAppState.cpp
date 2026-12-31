#include "WMPGAppState.h"

#include "WMPGApiDataProvider.h"
#include "WMPGJsonWriter.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>

WMPGAppState::WMPGAppState()
	: m_dataDirectory(WMPGGetDataDirectory()),
	m_settingsPath(m_dataDirectory / "settings.json"),
	m_tokenPath(m_dataDirectory / "token.txt")
	{
	LoadSettings();
	LoadPlayoffChoices();
	}

void WMPGAppState::StartLoad(const WMPGCompetition& selectedCompetition)
	{
	if (m_loadTask.IsRunning())
		return;

	competition = selectedCompetition;
	selectedPlayer.reset();
	loadError.clear();

	WMPGLoadOptions options;
	options.forceRefresh = forceRefresh;
	options.loadPlayerDetails = loadPlayerDetails;

	// Le job recoit des copies (client compris) : l'interface peut changer le token (reconnexion)
	// pendant le chargement sans course avec le thread de chargement.
	const WMPGClient apiClient = client;
	const std::filesystem::path cacheDirectory = m_dataDirectory / "cache";

	m_loadTask.Start([apiClient, cacheDirectory, selectedCompetition, options](const WMPGProgressCallback& progress, const std::atomic<bool>& cancelRequested)
		{
		WMPGLoadOptions jobOptions = options;
		jobOptions.cancelRequested = &cancelRequested;

		WMPGApiDataProvider provider(apiClient, WMPGCache(cacheDirectory));

		// Une journee a pu commencer ou se terminer depuis la lecture de la liste des competitions : etat relu,
		// sinon la preparation porterait sur la mauvaise journee.
		WMPGCompetition current = selectedCompetition;
		std::string stateError;
		if (apiClient.IsAuthenticated() && current.type == WMPGCompetitionType::League && !current.divisionId.empty())
			{
			try { apiClient.RefreshLeagueState(current); }
			catch (const std::exception& exception) { stateError = exception.what(); }
			}

		WMPGMercatoDataSet dataSet = provider.Load(current, jobOptions, progress);
		if (!stateError.empty())
			dataSet.warnings.push_back("Etat de la ligue non relu, la journee a preparer peut etre fausse (" + stateError + ").");
		return dataSet;
		});
	}

// Nouveau jeu de donnees : corrections manuelles, puis recalcul du pipeline ; les compteurs de
// generation previennent les panneaux.
void WMPGAppState::Update()
	{
	engine.PollOptimization();
	PollPlayerDetails();

	if (auto error = m_loadTask.TakeError())
		loadError = *error;

	if (auto dataSet = m_loadTask.TakeResult())
		{
		engine.SetDataSet(std::move(*dataSet));
		ApplyCorrections();
		Recalculate();
		forceRefresh = false;
		dataGeneration++;
		m_playerDetailsFailed.clear();
		inputGeneration++;
		}
	}

void WMPGAppState::RequestPlayerDetails(const std::string& playerId)
	{
	if (m_playerDetailsTask.valid() || !engine.HasData() || m_playerDetailsFailed.count(playerId))
		return;

	const WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	const auto index = FindPlayerIndex(playerId);
	if (!index || dataSet.players[*index].currentSeason.matchesComplete)
		return;

	// Copies, comme pour le chargement : le token peut changer pendant la requete.
	const WMPGClient apiClient = client;
	const std::filesystem::path cacheDirectory = m_dataDirectory / "cache";
	const int season = dataSet.league.season;

	m_playerDetailsId = playerId;
	m_playerDetailsGeneration = dataGeneration;
	m_playerDetailsTask = std::async(std::launch::async, [apiClient, cacheDirectory, playerId, season]()
		{
		PlayerDetailsResult result;
		try
			{
			WMPGApiDataProvider provider(apiClient, WMPGCache(cacheDirectory));
			result.details = provider.FetchPlayerDetails(playerId, season, result.error);
			}
		catch (const std::exception& exception) { result.error = exception.what(); }
		return result;
		});
	}

// Resultat applique sur le thread de l'interface : les calculs en arriere-plan travaillent sur des
// copies du jeu de donnees. Pas de recalcul automatique : le detail sert a l'affichage, et sera
// pris en compte au prochain calcul (titularisation hors blessures et suspensions).
void WMPGAppState::PollPlayerDetails()
	{
	if (!m_playerDetailsTask.valid() || m_playerDetailsTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	PlayerDetailsResult result = m_playerDetailsTask.get();
	if (m_playerDetailsGeneration != dataGeneration || !engine.HasData())
		return;   // Donnees rechargees entre-temps : la fenetre redemandera si besoin.

	const auto index = FindPlayerIndex(m_playerDetailsId);
	if (!index) return;

	WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	WMPGPlayerProfile& player = dataSet.players[*index];
	if (result.details)
		WMPGApiDataProvider::ApplyFetchedPlayerDetails(player, *result.details, dataSet);

	if (!player.currentSeason.matchesComplete)
		{
		m_playerDetailsFailed[m_playerDetailsId] = (result.error.empty() ? "detail sans matchs pour ce championnat" : result.error);
		}
	}

void WMPGAppState::ApplyCorrections()
	{
	if (!engine.HasData()) return;

	// Fichier de corrections relu seulement quand le championnat change.
	WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	const int championshipId = std::atoi(dataSet.league.championshipId.c_str());
	if (corrections.GetChampionshipId() != championshipId)
		corrections.Load(championshipId);

	correctionMessages = WMPGApplyCorrections(corrections, WMPGCorrectionGameweek(dataSet), dataSet.players).contradicted;
	}

void WMPGAppState::OnCorrectionsEdited()
	{
	corrections.Save();
	ApplyCorrections();
	Recalculate();
	inputGeneration++;
	correctionsGeneration++;
	}

void WMPGAppState::OnParametersEdited()
	{
	SaveSettings();

	if (autoRecalculate)
		Recalculate();
	}

void WMPGAppState::Recalculate()
	{
	if (!engine.HasData())
		return;

	// Evaluation et prix seulement : l'optimisation de l'effectif (longue) ne se lance qu'au clic sur Optimiser,
	// jamais au chargement ni apres une modification.
	engine.Run(false);
	}

void WMPGAppState::SaveSettings()
	{
	engine.SaveSettings(m_settingsPath, WMPGInterfaceSettings{ autoRecalculate });
	}

void WMPGAppState::LoadSettings()
	{
	WMPGInterfaceSettings interfaceSettings{ autoRecalculate };
	engine.LoadSettings(m_settingsPath, &interfaceSettings);
	autoRecalculate = interfaceSettings.autoRecalculate;
	}

void WMPGAppState::ResetAllSettings()
	{
	for (std::size_t i = 0; i < engine.GetEvaluators().Count(); ++i) engine.GetEvaluators().At(i).GetParameters().ResetToDefaults();
	for (std::size_t i = 0; i < engine.GetPricingModels().Count(); ++i) engine.GetPricingModels().At(i).GetParameters().ResetToDefaults();
	for (std::size_t i = 0; i < engine.GetOptimizers().Count(); ++i) engine.GetOptimizers().At(i).GetParameters().ResetToDefaults();
	for (std::size_t i = 0; i < engine.GetLineupOptimizers().Count(); ++i) engine.GetLineupOptimizers().At(i).GetParameters().ResetToDefaults();

	OnParametersEdited();
	}

// --- Bonus a garder pour les playoffs choisis a la main ---

std::string WMPGAppState::MyTeamId() const
	{
	return engine.HasData() && engine.GetDataSet().matchDay ? engine.GetDataSet().matchDay->myTeamId : std::string();
	}

const std::map<WMPGBonus, int>* WMPGAppState::GetPlayoffChoice() const
	{
	const auto it = m_playoffChoices.find(MyTeamId());
	return it == m_playoffChoices.end() ? nullptr : &it->second;
	}

void WMPGAppState::SetPlayoffChoice(const std::optional<std::map<WMPGBonus, int>>& keep)
	{
	const std::string team = MyTeamId();
	if (team.empty()) return;
	if (keep) m_playoffChoices[team] = *keep;
	else m_playoffChoices.erase(team);
	if (playoffBonuses && playoffBonusesGeneration == inputGeneration) playoffBonuses->ApplyChoice(GetPlayoffChoice());
	playoffChoiceVersion++;

	WMPGJsonWriter writer;
	writer.BeginObject();
	for (const auto& [id, bonuses] : m_playoffChoices)
		{
		writer.Key(id).BeginObject();
		for (const auto& [bonus, quantity] : bonuses)
			if (quantity > 0) writer.Key(WMPGBonusApiName(bonus)).Integer(quantity);
		writer.EndObject();
		}
	writer.EndObject();
	std::ofstream stream(m_dataDirectory / "playoff_bonuses.json", std::ios::binary | std::ios::trunc);
	stream << writer.GetString();
	}

void WMPGAppState::LoadPlayoffChoices()
	{
	std::ifstream stream(m_dataDirectory / "playoff_bonuses.json", std::ios::binary);
	if (!stream) return;
	try
		{
		const Water::WUJson root = Water::WUJson::Parse(std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()));
		for (const std::string& team : root.GetKeys())
			{
			std::map<WMPGBonus, int> keep;   // Vide : l'utilisateur ne veut rien garder.
			const Water::WUJson bonuses = root.Get(team);
			for (const std::string& name : bonuses.GetKeys())
				if (const WMPGBonus bonus = WMPGBonusFromApiName(name); bonus != WMPGBonus::None)
					keep[bonus] = static_cast<int>(bonuses.Get(name).GetInteger(0));
			m_playoffChoices[team] = std::move(keep);
			}
		}
	catch (...) {}   // Fichier illisible : choix du calcul.
	}

// Token en clair dans WaterMPGData/token.txt (a ne pas partager ; nettoye par WMPGClient::SetToken).
std::string WMPGAppState::LoadSavedToken() const
	{
	std::ifstream stream(m_tokenPath, std::ios::binary);
	if (!stream)
		return {};

	return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	}

void WMPGAppState::SaveToken(const std::string& token) const
	{
	std::error_code error;
	std::filesystem::create_directories(m_tokenPath.parent_path(), error);

	std::ofstream stream(m_tokenPath, std::ios::binary | std::ios::trunc);
	stream << token;
	}

WMPGLeaguePhase WMPGAppState::GetPhase() const
	{
	if (!engine.HasData()) return WMPGLeaguePhase::Unknown;

	const auto& matchDay = engine.GetDataSet().matchDay;
	return matchDay ? matchDay->phase : WMPGLeaguePhase::Mercato;
	}

std::optional<std::size_t> WMPGAppState::FindPlayerIndex(const std::string& playerId) const
	{
	const auto& players = engine.GetDataSet().players;
	for (std::size_t i = 0; i < players.size(); ++i)
		if (players[i].id == playerId)
			return i;
	return std::nullopt;
	}
