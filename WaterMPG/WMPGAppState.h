#pragma once

// Etat partage entre les panneaux de l'application.
//
// Point d'entree du pipeline cote interface : client MPG (token), competition selectionnee,
// chargement en arriere-plan (WMPGLoadTask + WMPGApiDataProvider), corrections manuelles,
// puis moteur (WMPGMercatoEngine : evaluation, cotation, optimisation). Tout est manipule sur
// le thread de l'interface ; seul le job de chargement tourne a part, sur des copies.
//
// Fichiers dans WaterMPGData (a cote de l'executable) : settings.json (parametres des modules),
// token.txt (token MPG), cache/ (reponses brutes), corrections/ (corrections manuelles).

#include "WMPGClient.h"
#include "WMPGCompetition.h"
#include "WMPGCorrections.h"
#include "WMPGLoadTask.h"
#include "WMPGMercatoEngine.h"

#include <filesystem>
#include <optional>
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

		std::filesystem::path m_dataDirectory;
		std::filesystem::path m_settingsPath;
		std::filesystem::path m_tokenPath;
	};
