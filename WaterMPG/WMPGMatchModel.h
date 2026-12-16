#pragma once

// Modele neutre d'un match MPG entre deux coachs : feuilles de match (compo,
// remplacants, remplacements tactiques, capitaine, bonus) et prestations
// reelles des joueurs. Il est rempli depuis l'API (match en direct ou termine)
// ou par la preparation de la composition (simulation), puis consomme par le
// moteur de match (WMPGMatchEngine).
//
// Les joueurs sont references par un index dans WMPGMatch::players : le moteur
// est appele des milliers de fois par la simulation, il doit rester leger.

#include "WMPGPlayer.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

// Bonus MPG (noms techniques de l'API entre parentheses).
enum class WMPGBonus
	{
	None,
	RemoveGoal,         // Valise a Nanard (removeGoal) : annule le but du joueur adverse vise.
	BoostOnePlayer,     // McDo+ (boostOnePlayer) : +1 a un joueur.
	NerfGoalkeeper,     // Suarez (nerfGoalkeeper) : -1 au gardien adverse.
	BoostAllPlayers,    // Zahia (boostAllPlayers) : +0,5 a tous ses joueurs.
	Mirror,             // Miroir (mirror) : retourne le bonus adverse.
	BlockTacticalSubs,  // Tonton Pat' (blockTacticalSubs) : bloque les remplacements tactiques adverses.
	FourStrikers,       // 4-2-4 (fourStrikers) : autorise la formation 4-2-4.
	NerfAllPlayers,     // Cheat Code (nerfAllPlayers) : -0,5 a chaque joueur de champ adverse.
	Count
	};

constexpr int WMPG_BONUS_COUNT = static_cast<int>(WMPGBonus::Count);

const char* WMPGBonusApiName(WMPGBonus bonus);
const char* WMPGBonusName(WMPGBonus bonus);
const char* WMPGBonusDescription(WMPGBonus bonus);
WMPGBonus WMPGBonusFromApiName(const std::string& name);

// Formations : "343" -> { 1, 3, 4, 3 } (gardien, defenseurs, milieux, attaquants).
using WMPGComposition = std::array<int, 4>;

// Faux si le texte n'est pas 3 chiffres de 1 a 6 totalisant 10 joueurs de champ.
bool WMPGParseComposition(const std::string& composition, WMPGComposition& counts);
// Formations autorisees sans bonus (le 4-2-4 demande le bonus fourStrikers).
const std::vector<std::string>& WMPGStandardCompositions();
constexpr const char* WMPG_FOUR_STRIKERS_COMPOSITION = "424";

// Etat de la prestation reelle d'un joueur sur la journee.
enum class WMPGPerformanceState
	{
	Played,         // Note connue (definitive ou provisoire si son match est en cours).
	DidNotPlay,     // Son match est termine (ou il est blesse / suspendu) sans qu'il ait joue.
	Pending         // Son match n'a pas encore eu lieu.
	};

struct WMPGMatchPlayer
	{
	std::string id;
	std::string name;
	std::string clubId;
	WMPGPlayerPosition position = WMPGPlayerPosition::Goalkeeper;

	WMPGPerformanceState state = WMPGPerformanceState::Pending;
	double rating = 0.0;    // Note MPG si state == Played.
	int goals = 0;
	int ownGoals = 0;

	// Informations d'affichage (direct).
	bool matchLive = false;
	std::string matchTime;
	};

struct WMPGTacticalSub
	{
	int starter = -1;       // Index du titulaire.
	int sub = -1;           // Index du remplacant.
	double threshold = 5.0; // Le remplacant entre si la note du titulaire est strictement inferieure.

	bool operator==(const WMPGTacticalSub&) const = default;
	};

// Remplacement live (ligues avec remplacements en direct) : fait par le coach pendant la journee.
struct WMPGLiveSub
	{
	int slot = 0;           // Case de la compo (0..10).
	int sub = -1;           // Joueur entrant.
	int subOff = -1;        // Joueur sortant.
	};

struct WMPGTeamSheet
	{
	std::string teamId;
	std::string teamName;

	std::string composition = "343";

	// 11 titulaires dans l'ordre MPG : gardien, defenseurs, milieux, attaquants (-1 : poste vide).
	std::vector<int> starters;
	// Remplacants (7 au plus, dont un gardien), dans l'ordre de priorite.
	std::vector<int> bench;

	int captain = -1;
	std::vector<WMPGTacticalSub> tacticalSubs;

	// Remplacements live : pas de remplacement automatique ni tactique, un titulaire
	// absent non remplace par le coach devient un Rotaldo.
	bool liveSubstitutes = false;
	std::vector<WMPGLiveSub> liveSubs;

	WMPGBonus bonus = WMPGBonus::None;
	int bonusTarget = -1;   // McDo+ : notre joueur booste. Valise : joueur adverse vise.

	bool HasLineup() const;     // 11 cases dont au moins un titulaire.
	};

// Qui gagne un duel a egalite de note (but MPG). Verifie sur 72 matchs termines :
// ligue aller-retour -> l'equipe a domicile ; ligue aller simple (gameSettings.isOneWay,
// "Ligue Express", terrain neutre) et tournoi -> l'attaquant.
enum class WMPGTieBreak
	{
	Home,
	Attacker
	};

struct WMPGMatch
	{
	std::vector<WMPGMatchPlayer> players;
	WMPGTeamSheet home;
	WMPGTeamSheet away;
	WMPGTieBreak tieBreak = WMPGTieBreak::Home;

	int FindPlayer(const std::string& id) const;
	int AddPlayer(const WMPGMatchPlayer& player);     // Renvoie l'index existant si deja present.
	};

// --- Resultat --------------------------------------------------------------------

enum class WMPGLineupOrigin
	{
	Starter,
	TacticalSub,    // Remplacement tactique (note du titulaire sous le seuil).
	LiveSub,        // Remplacement live fait par le coach.
	Replacement,    // Remplace un titulaire qui n'a pas joue.
	Rotaldo         // Aucun remplacant disponible : note forfaitaire.
	};

struct WMPGLineupEntry
	{
	int player = -1;                // -1 pour un Rotaldo.
	int replaced = -1;              // Titulaire remplace.
	WMPGPlayerPosition line = WMPGPlayerPosition::Goalkeeper;
	WMPGLineupOrigin origin = WMPGLineupOrigin::Starter;

	bool pending = false;           // Note pas encore connue (match a venir).

	double rating = 0.0;            // Note du joueur (malus de poste inclus).
	double bonus = 0.0;             // Total des bonus / malus.
	double finalRating = 0.0;

	double positionPenalty = 0.0;   // Remplacant d'un poste different.
	double defenseBonus = 0.0;
	double captainBonus = 0.0;
	double specialBonus = 0.0;      // McDo+, Zahia, Suarez, Cheat Code.

	int goals = 0;                  // Buts reels comptes.
	int canceledGoals = 0;          // Buts reels annules (Arret MPG, Valise).
	bool mpgGoal = false;
	bool mpgGoalCanceled = false;
	int linesPassed = 0;            // Lignes adverses franchies lors de la tentative de but MPG.
	int linesToPass = 0;
	};

struct WMPGTeamResult
	{
	std::vector<WMPGLineupEntry> lineup;    // 11 entrees, ordre des postes.

	WMPGBonus effectiveBonus = WMPGBonus::None; // Bonus reellement applique (apres Miroir).
	bool bonusStolen = false;               // Bonus vole par un Miroir adverse.

	int realGoals = 0;
	int mpgGoals = 0;
	int ownGoalsConceded = 0;               // CSC de nos joueurs (comptent pour l'adversaire).
	int rotaldoOwnGoals = 0;                // CSC dus aux Rotaldos (comptent pour l'adversaire).
	int keeperSaves = 0;                    // Buts adverses annules par notre gardien.
	int valiseCancels = 0;                  // Buts adverses annules par notre Valise.

	int score = 0;
	int pendingPlayers = 0;
	double average = 0.0;                   // Moyenne des notes finales.

	std::vector<std::string> events;
	};

struct WMPGMatchResult
	{
	WMPGTeamResult home;
	WMPGTeamResult away;

	int Points(bool homeSide) const;        // 3 victoire, 1 nul, 0 defaite.
	};
