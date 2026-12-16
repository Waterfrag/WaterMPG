#pragma once

// Corrections manuelles des donnees MPG (statut, poste), par championnat.
//
// Les donnees MPG brutes restent dans le cache ; les corrections sont gardees a part
// (WaterMPGData/corrections/championnat_<id>.json) et reappliquees apres chaque chargement.
// Une correction porte sur une plage de journees du championnat (Ligue Super : ses propres
// journees). Non forcee, elle s'efface devant MPG si la valeur MPG a change depuis la saisie
// ("contredite") ; forcee, elle s'applique toujours.
//
// Saisie dans le panneau joueur ; appliquee par WMPGAppState::ApplyCorrections apres chaque
// chargement et a chaque modification, et par le post mortem pour chaque journee analysee.
//
// Format du fichier : { "championshipId": n, "corrections": [ { "playerId", "playerName",
// "kind": "statut" | "poste", "value", "valueName" (lisible, ignore a la lecture), "from", "to"
// (0 : sans fin), "forced", "source" (-1 : inconnue), "createdAt" } ] }.

#include "WMPGMercatoData.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

enum class WMPGCorrectionKind
	{
	Availability,       // value : WMPGPlayerAvailability.
	Position            // value : WMPGPlayerPosition.
	};

const char* WMPGCorrectionKindName(WMPGCorrectionKind kind);
std::string WMPGCorrectionValueName(WMPGCorrectionKind kind, int value);

struct WMPGCorrection
	{
	std::string playerId;
	std::string playerName;         // Affichage seulement.

	WMPGCorrectionKind kind = WMPGCorrectionKind::Availability;
	int value = 0;

	int fromGameweek = 1;
	int toGameweek = 0;             // 0 : jusqu'a nouvel ordre.

	bool forced = false;
	int sourceValue = -1;           // Valeur MPG a la saisie (journee fromGameweek) ; -1 : inconnue.
	std::string createdAt;

	bool Covers(int gameweek) const { return gameweek >= fromGameweek && (toGameweek == 0 || gameweek <= toGameweek); }
	std::string RangeText() const;
	};

enum class WMPGCorrectionState
	{
	Applied,            // S'applique a la journee consideree.
	Contradicted,       // Non forcee, et MPG donne desormais une valeur autre que celle de la saisie et que la correction.
	Outside             // Journee hors de sa plage.
	};

class WMPGCorrectionSet
	{
	public:
		int GetChampionshipId() const { return m_championshipId; }
		const std::vector<WMPGCorrection>& GetCorrections() const { return m_corrections; }

		// Fichier du championnat (vide s'il n'existe pas encore). Faux si le fichier est illisible : le jeu
		// est alors vide, et un Save ulterieur ecraserait le fichier.
		bool Load(int championshipId);
		bool Save() const;

		void Add(WMPGCorrection correction);
		void Remove(std::size_t index);
		void SetForced(std::size_t index, bool forced);

		// Correction qui s'applique (la plus recente) pour ce joueur, cette information et cette journee ;
		// sourceValue : valeur MPG actuelle pour detecter une contradiction (-1 : inconnue).
		const WMPGCorrection* Find(const std::string& playerId, WMPGCorrectionKind kind, int gameweek, int sourceValue) const;
		static WMPGCorrectionState StateOf(const WMPGCorrection& correction, int gameweek, int sourceValue);

		static std::filesystem::path FilePath(int championshipId);

	private:
		int m_championshipId = 0;
		std::vector<WMPGCorrection> m_corrections;
	};

// Journee a laquelle s'appliquent les corrections du jeu de donnees courant : prochain match
// de la ligue (preparation), sinon debut de la periode du mercato.
int WMPGCorrectionGameweek(const WMPGMercatoDataSet& dataSet);

struct WMPGCorrectionReport
	{
	int applied = 0;
	std::vector<std::string> contradicted;      // Messages (une ligne par correction contredite).
	};

// Remet chaque joueur a ses valeurs MPG (gardees au premier appel), puis applique les corrections
// de la journee.
WMPGCorrectionReport WMPGApplyCorrections(const WMPGCorrectionSet& corrections, int gameweek, std::vector<WMPGPlayerProfile>& players);

// Statut MPG (liste /championship-players-statuses) -> disponibilite.
WMPGPlayerAvailability WMPGAvailabilityFromMpgStatus(int status);
