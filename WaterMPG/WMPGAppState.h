#pragma once

// Etat partage entre les panneaux de l'application.
//
// Point d'entree du pipeline cote interface : client MPG (token), competition selectionnee,
// chargement en arriere-plan (WMPGLoadTask + WMPGApiDataProvider), corrections manuelles,
// puis moteur (WMPGMercatoEngine : evaluation, cotation, optimisation). Tout est manipule sur
// le thread de l'interface ; seul le job de chargement tourne a part, sur des copies.
//
// Fichiers dans WaterMPGData (a cote de l'executable) : settings.json (parametres des modules),
// playoff_bonuses.json (bonus a garder choisis a la main), token.txt (token MPG), cache/ (reponses brutes), corrections/ (corrections manuelles).

#include "WMPGClient.h"
#include "WMPGCompetition.h"
#include "WMPGCorrections.h"
#include "WMPGLeagueAnalysis.h"
#include "WMPGLoadTask.h"
#include "WMPGMercatoEngine.h"

#include <WUJson.h>

#include <filesystem>
#include <future>
#include <optional>
#include <map>
#include <string>

class WMPGAppState
	{
	public:
		WMPGAppState();

		WMPGClient client;
		WMPGMercatoEngine engine;

		std::optional<WMPGCompetition> competition;
		std::optional<std::size_t> selectedPlayer;

		// Options du prochain chargement (WMPGLoadOptions) ; forceRefresh retombe a faux apres un chargement reussi.
		bool forceRefresh = false;
		bool loadPlayerDetails = false;
		// Recalcul du pipeline a chaque modification de parametre (sinon a la demande).
		bool autoRecalculate = false;   // Faux par defaut : le calcul est long, plusieurs reglages modifies d'affilee lanceraient autant de calculs.

		std::string loadError;

		// Incremente a chaque nouveau jeu de donnees (les panneaux relancent leurs calculs).
		int dataGeneration = 0;
		// Incremente a chaque nouveau jeu de donnees et a chaque correction manuelle (calculs a refaire).
		int inputGeneration = 0;
		int correctionsGeneration = 0;

		// Bonus a garder pour les playoffs, calcules par la preparation ou l'analyse de ligue (la premiere ouverte) et
		// repris par l'autre : valables pour cette inputGeneration seulement.
		std::optional<WMPGPlayoffBonusPlan> playoffBonuses;
		int playoffBonusesGeneration = -1;
		void SetPlayoffBonuses(const WMPGPlayoffBonusPlan& plan, int generation)
			{
			if (generation != inputGeneration) return;
			playoffBonuses = plan;
			playoffBonuses->ApplyChoice(GetPlayoffChoice());
			playoffBonusesGeneration = generation;
			}
		std::optional<WMPGPlayoffBonusPlan> GetPlayoffBonuses() const
			{ return playoffBonusesGeneration == inputGeneration ? playoffBonuses : std::nullopt; }

		// Bonus que l'utilisateur veut garder pour les playoffs, par equipe (donc par ligue et par saison) : playoff_bonuses.json.
		// nullptr : choix du calcul. playoffChoiceVersion change a chaque modification (les panneaux refont leurs calculs).
		int playoffChoiceVersion = 0;
		const std::map<WMPGBonus, int>* GetPlayoffChoice() const;
		void SetPlayoffChoice(const std::optional<std::map<WMPGBonus, int>>& keep);

		// Corrections manuelles du championnat charge (statut, poste), reappliquees apres chaque chargement.
		WMPGCorrectionSet corrections;
		std::vector<std::string> correctionMessages;   // Corrections ignorees (contredites par MPG).

		// Sauvegarde les corrections, les reapplique et relance les calculs.
		void OnCorrectionsEdited();

		// Etape de la competition chargee (Mercato pour une simulation).
		WMPGLeaguePhase GetPhase() const;

		// Index d'un joueur dans le jeu de donnees (selection dans les panneaux).
		std::optional<std::size_t> FindPlayerIndex(const std::string& playerId) const;

		// Charge les donnees d'une competition en arriere-plan.
		void StartLoad(const WMPGCompetition& selectedCompetition);
		void CancelLoad() { m_loadTask.Cancel(); }
		bool IsLoading() const { return m_loadTask.IsRunning(); }
		void GetLoadProgress(std::string& step, float& progress) const { m_loadTask.GetProgress(step, progress); }

		// Saison complete d'un joueur (detail match par match) chargee a la demande, en arriere-plan : le
		// chargement ne la recupere que pour certains joueurs (effectifs du match, cibles du mercato).
		// Sans effet si elle est deja la, en cours, ou a deja echoue pour ce jeu de donnees.
		void RequestPlayerDetails(const std::string& playerId);
		bool IsLoadingPlayerDetails(const std::string& playerId) const { return m_playerDetailsTask.valid() && m_playerDetailsId == playerId; }
		// Echec du chargement de ce joueur pour le jeu de donnees courant (nullptr sinon).
		const std::string* GetPlayerDetailsError(const std::string& playerId) const
			{
			const auto iterator = m_playerDetailsFailed.find(playerId);
			return iterator == m_playerDetailsFailed.end() ? nullptr : &iterator->second;
			}

		// A appeler a chaque image : recupere le resultat du chargement.
		void Update();

		// Parametres modifies : sauvegarde settings.json et recalcule si le recalcul automatique est actif.
		void OnParametersEdited();
		// Evaluation + cotation ; au mercato, optimisation de l'effectif en plus (en arriere-plan).
		void Recalculate();

		// Reapplique les corrections du championnat charge a la journee courante (WMPGCorrectionGameweek).
		void ApplyCorrections();

		void SaveSettings();
		void LoadSettings();
		void ResetAllSettings();

		const std::filesystem::path& GetDataDirectory() const { return m_dataDirectory; }
		const std::filesystem::path& GetSettingsPath() const { return m_settingsPath; }

		// Token MPG memorise entre deux lancements (vide si aucun).
		std::string LoadSavedToken() const;
		void SaveToken(const std::string& token) const;

	private:
		WMPGLoadTask m_loadTask;

		struct PlayerDetailsResult
			{
			std::optional<Water::WUJson> details;
			std::string error;
			};
		std::future<PlayerDetailsResult> m_playerDetailsTask;
		std::string m_playerDetailsId;
		int m_playerDetailsGeneration = 0;            // dataGeneration au lancement (resultat ignore apres un rechargement).
		std::map<std::string, std::string> m_playerDetailsFailed;  // Echecs du jeu de donnees courant (pas de nouvel essai a chaque image).
		void PollPlayerDetails();

		std::map<std::string, std::map<WMPGBonus, int>> m_playoffChoices;
		std::string MyTeamId() const;
		void LoadPlayoffChoices();

		std::filesystem::path m_dataDirectory;
		std::filesystem::path m_settingsPath;
		std::filesystem::path m_tokenPath;
	};
