#pragma once

// Modele de donnees neutre du mercato.
// Il est rempli par un WMPGDataProvider (API MPG ou autre source) et consomme
// par l'evaluation, la cotation et l'optimisation. Aucune de ces etapes ne
// connait la source des donnees.

#include "WMPGMatchDay.h"
#include "WMPGPlayer.h"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

constexpr std::size_t WMPG_POSITION_COUNT = 4;

inline std::size_t WMPGPositionIndex(WMPGPlayerPosition position) { return static_cast<std::size_t>(position); }
inline WMPGPlayerPosition WMPGPositionFromIndex(std::size_t index) { return static_cast<WMPGPlayerPosition>(index); }

const char* WMPGPositionShortName(WMPGPlayerPosition position);
const char* WMPGPositionName(WMPGPlayerPosition position);

// Poste fin MPG (ultraPosition) : permet notamment de reperer les defenseurs
// lateraux / offensifs et les milieux offensifs.
enum class WMPGUltraPosition
	{
	Unknown = 0,
	Goalkeeper = 10,
	CentralDefender = 20,
	FullBack = 21,
	DefensiveMidfielder = 30,
	OffensiveMidfielder = 31,
	Forward = 40
	};

const char* WMPGUltraPositionShortName(WMPGUltraPosition position);

// Prestation d'un joueur sur un match reel.
struct WMPGPlayerMatchStats
	{
	int gameweek = 0;
	std::string opponentClubId;
	bool home = false;

	bool played = false;
	bool started = false;
	int minutes = 0;

	std::optional<double> rating;
	int goals = 0;
	int penaltyGoals = 0;
	int ownGoals = 0;
	int assists = 0;
	bool cleanSheet = false;

	// Raison de l'absence (enum MPG playerPerformances) : 4 blesse, 5 suspendu, 6 hors du groupe, 0 sinon.
	int absenceStatus = 0;
	bool Unavailable() const { return !played && (absenceStatus == 4 || absenceStatus == 5); }
	};

// Statistiques d'un joueur sur une saison.
struct WMPGPlayerSeasonStats
	{
	int season = 0;

	int clubMatches = 0;        // Matchs joues par le club sur la periode (denominateur du taux de titularisation).
	int matchesPlayed = 0;
	int matchesStarted = 0;
	int minutes = 0;

	std::optional<double> averageRating;
	int goals = 0;
	int penaltyGoals = 0;
	int assists = 0;
	int cleanSheets = 0;
	int yellowCards = 0;
	int redCards = 0;
	std::string countedUntil;   // Date (ISO) du dernier match deja compte dans les totaux (pool MPG : mis a jour avec retard).

	// Detail match par match, du plus ancien au plus recent (peut etre vide).
	std::vector<WMPGPlayerMatchStats> matches;
	bool matchesComplete = false;   // matches couvre toute la saison (detail joueur charge), sinon seulement les derniers matchs.

	// Statuts MPG publies avant chaque journee jouee (/championship-players-statuses) : journee -> 1 incertain,
	// 2 blesse, 3 suspendu, 6 absent. Un joueur non liste etait disponible. Saison en cours : meme numerotation
	// que matches (journee de la competition en Ligue Super) ; saison N-1 : journee du championnat reel.
	std::map<int, int> statusHistory;
	int statusHistoryGameweeks = 0;   // Journees dont la liste a ete lue (0 : historique non charge).

	// Statut publie avant la journee (0 si non liste).
	int StatusAt(int gameweek) const
		{
		const auto found = statusHistory.find(gameweek);
		return found != statusHistory.end() ? found->second : 0;
		}

	bool HasData() const { return matchesPlayed > 0 || !matches.empty(); }
	};

// Statut MPG du joueur pour la prochaine journee.
enum class WMPGPlayerAvailability
	{
	Available,
	Uncertain,      // Incertain.
	Injured,        // Blesse.
	Suspended,      // Suspendu.
	Absent,         // Absent (selection nationale, raison personnelle...).
	Unknown
	};

const char* WMPGAvailabilityName(WMPGPlayerAvailability availability);

// Statut d'une source externe de blessures et suspensions (Betinf : www.betinf.com), rapproche du joueur MPG.
// MPG reste la reference : la source ne fait que completer un joueur que MPG donne disponible (liste MPG de la
// journee a venir souvent partielle en debut de semaine), jamais l'inverse.
struct WMPGExternalStatus
	{
	std::string source;             // "Betinf".
	std::string marker;             // Marqueur de la source : "?+" probable, "?" incertain, "?-" peu probable, "-" forfait, "s" suspendu, "" blesse sans pronostic.
	std::string reason;             // Blessure ou motif ("Hamstring", "Knee"...), vide si inconnu.
	std::string date;               // Mise a jour de l'entree (AAAA-MM-JJ).
	std::string sourceUpdated;      // Mise a jour de la page source ("19.12.2026 07:15 GMT").
	WMPGPlayerAvailability availability = WMPGPlayerAvailability::Available;   // Traduction du marqueur.
	bool outdated = false;          // Le joueur a joue (ou le club, pour une suspension) depuis : entree ignoree.
	bool applied = false;           // A remplace le statut MPG "disponible".
	};

// Encheres observees sur MPGStats (www.mpgstats.fr) pour un joueur : par taille de ligue, part des ligues
// ou il est achete a chaque tour et distribution du prix paye au premier tour (quand il est achete).
struct WMPGAuctionMarket
	{
	struct Sample
		{
		int sales = 0;                                  // Ventes observees (tous tours).
		std::array<double, 3> buyRate = {};             // Part des ligues ou il est achete au tour 1, 2, 3 (0..1).
		std::vector<std::pair<double, double>> quantiles; // (probabilite cumulee, prix) : min, deciles, quartiles, max.
		bool Valid() const { return quantiles.size() >= 2; }
		};

	// Index 0 : toutes tailles ; 1, 2, 3 : ligues de 6, 8, 10 coachs.
	std::array<Sample, 4> samples;

	// Echantillon le plus proche de la taille de ligue (assez de ventes), sinon toutes tailles.
	const Sample* Select(int coachCount, int minimumSales = 8) const;

	// Prix median paye (quand il est achete au premier tour).
	double MedianPrice(int coachCount) const;

	// Probabilite de remporter le joueur avec cette mise au tour donne : personne d'autre ne l'achete a ce
	// tour, ou la meilleure autre mise (le prix qu'il aurait atteint) est inferieure a la notre.
	// winTies : nos offres sont les plus anciennes, elles gagnent les egalites (regle MPG) ; sinon priorite uniforme.
	double OpponentPurchaseRate(int turn, int coachCount) const;
	double WinProbability(double bid, int turn, int coachCount, int floor = 1, bool winTies = false) const;
	};

// Echantillon recent observe dans recentLeagues ligues, lisse par l'equivalent de smoothingLeagues ligues de
// l'echantillon courant (utile seulement quand les ventes recentes sont rares). Taux d'achat et distribution du prix
// sont ceux du melange. Sans ligue recente : echantillon courant.
WMPGAuctionMarket::Sample WMPGBlendRecentSample(const WMPGAuctionMarket::Sample& current, const WMPGAuctionMarket::Sample& recent,
	double recentLeagues, double smoothingLeagues = 10.0);

struct WMPGPlayerProfile
	{
	std::string id;
	std::string firstName;
	std::string lastName;
	std::string clubId;

	WMPGPlayerPosition position = WMPGPlayerPosition::Goalkeeper;
	WMPGUltraPosition ultraPosition = WMPGUltraPosition::Unknown;

	int quotation = 1;          // Cote MPG : mise minimale.

	WMPGPlayerSeasonStats currentSeason;
	std::optional<WMPGPlayerSeasonStats> previousSeason;

	WMPGPlayerAvailability availability = WMPGPlayerAvailability::Available;
	std::optional<double> forcedPlayProbability;     // Diagnostic (post mortem "oracle") : remplace la probabilite d'avoir une note.

	// Valeurs MPG avant corrections manuelles (gardees par WMPGApplyCorrections).
	std::optional<WMPGPlayerAvailability> mpgAvailability;
	std::optional<WMPGPlayerPosition> mpgPosition;

	// Statut d'une source externe (Betinf), si le joueur y figure. Quand applied, availability en vient
	// (mpgAvailability garde la valeur MPG, a laquelle se rapportent les corrections manuelles).
	std::optional<WMPGExternalStatus> externalStatus;

	// Evenement du dernier match joue par son club, lu dans le detail MPG du match (publie des la fin du match,
	// avant les listes de statuts) : sortie sur blessure (incertain, gravite inconnue) ou suspension pour le
	// prochain match (rouge direct, second jaune, jaune qui atteint un seuil de suspension du championnat).
	struct LastMatchEvent
		{
		enum class Kind { InjuryExit, StraightRed, SecondYellow, YellowAccumulation };
		Kind kind = Kind::InjuryExit;
		int gameweek = 0;           // Journee de la competition (0 : match hors competition, journee reelle non comptee en Ligue Super).
		int realGameweek = 0;       // Journee du championnat reel.
		std::string minute;         // "73'".
		std::string date;           // Date du match (AAAA-MM-JJ).
		int yellowCards = 0;        // YellowAccumulation : jaunes de la saison dans la competition, ce match compris.
		bool applied = false;       // A complete le statut (MPG / Betinf le donnaient disponible, ou incertain pour une suspension).

		bool IsSuspension() const { return kind != Kind::InjuryExit; }
		WMPGPlayerAvailability Availability() const { return IsSuspension() ? WMPGPlayerAvailability::Suspended : WMPGPlayerAvailability::Uncertain; }
		std::string Describe() const;   // "sorti sur blessure J17 (73', 2026-12-19)", "5e jaune J16 (77', 2026-12-19)"...
		};
	std::optional<LastMatchEvent> lastMatchEvent;

	// Statut avant corrections manuelles : MPG, complete par Betinf et par le dernier match (une suspension
	// au dernier match prime sur Betinf, une sortie sur blessure non).
	WMPGPlayerAvailability SourceAvailability() const
		{
		if (lastMatchEvent && lastMatchEvent->applied && lastMatchEvent->IsSuspension()) return WMPGPlayerAvailability::Suspended;
		if (externalStatus && externalStatus->applied) return externalStatus->availability;
		if (lastMatchEvent && lastMatchEvent->applied) return lastMatchEvent->Availability();
		return mpgAvailability.value_or(availability);
		}

	std::optional<WMPGAuctionMarket> auctionMarket;  // Encheres MPGStats (ligues), si connues.

	std::string GetDisplayName() const;
	};

// Bilan d'un club sur une saison (sert a la force des equipes et au calendrier).
struct WMPGClubSeasonStats
	{
	int season = 0;

	int homeMatches = 0;
	int homeGoalsFor = 0;
	int homeGoalsAgainst = 0;

	int awayMatches = 0;
	int awayGoalsFor = 0;
	int awayGoalsAgainst = 0;

	int Matches() const { return homeMatches + awayMatches; }
	int GoalsFor() const { return homeGoalsFor + awayGoalsFor; }
	int GoalsAgainst() const { return homeGoalsAgainst + awayGoalsAgainst; }
	};

struct WMPGClubProfile
	{
	std::string id;
	std::string name;
	std::string shortName;

	// Ligue Super (joueurs de plusieurs championnats) : championnat reel du club, et journee de la
	// competition de chacune de ses journees reelles. Vides pour un championnat national.
	int realChampionshipId = 0;
	std::map<int, int> competitionGameweeks;

	WMPGClubSeasonStats currentSeason;
	std::optional<WMPGClubSeasonStats> previousSeason;

	// Classement Elo ClubElo (clubelo.com) : (date AAAA-MM-JJ, Elo), par date croissante. Vide si le club
	// n'est pas reconnu. Les backtests retirent les dates posterieures a la journee prevue.
	std::vector<std::pair<std::string, double>> eloHistory;

	std::optional<double> CurrentElo() const { return eloHistory.empty() ? std::nullopt : std::optional<double>(eloHistory.back().second); }
	};

// Match reel du championnat.
struct WMPGFixture
	{
	std::string id;
	int gameweek = 0;           // Journee de la competition (Ligue Super : sa propre numerotation).
	std::string date;           // ISO 8601, tel que fourni par la source.

	int championshipId = 0;     // Championnat reel du match (0 si inconnu).
	int realGameweek = 0;       // Journee dans ce championnat (egale a gameweek hors Ligue Super).

	std::string homeClubId;
	std::string awayClubId;

	std::optional<int> homeScore;
	std::optional<int> awayScore;

	bool IsPlayed() const { return homeScore.has_value() && awayScore.has_value(); }
	};

// Regles et calendrier de la ligue / du tournoi MPG.
struct WMPGLeagueContext
	{
	std::string competitionId;
	std::string competitionName;
	std::string divisionId;
	std::string championshipId;

	int season = 0;
	int coachCount = 8;
	int budget = 500;

	std::array<int, WMPG_POSITION_COUNT> minimumPlayers = { 2, 6, 6, 4 };
	// Option de ligue "Limiter les effectifs" (gameSettings.squadRestrictions) : effectif total maximal
	// (totalMaximumPlayers, 18 a 50 ; 30 sans l'option) ou maximum par poste (byPositions, 0 = pas de limite).
	// MPG compte les offres du tour en cours avec l'effectif.
	int maximumSquadSize = 30;
	std::array<int, WMPG_POSITION_COUNT> maximumPlayers = { 0, 0, 0, 0 };
	bool squadRestricted = false; // L'option est active dans la ligue.

	// Plafond du poste : min(maximum de l'optimiseur, limite de la ligue), jamais sous le minimum MPG.
	int PositionMaximum(std::size_t position, int optimizerMaximum) const
		{
		const int limit = maximumPlayers[position] > 0 ? (std::min)(optimizerMaximum, maximumPlayers[position]) : optimizerMaximum;
		return (std::max)(minimumPlayers[position], limit);
		}

	// Journees reelles couvertes par la competition MPG, playoffs inclus.
	int firstGameweek = 1;
	int lastGameweek = 1;
	int playoffGameweeks = 0;
	// Qualifies pour les playoffs (gameSettings.playoffsContestantsQuantity : 2, 4, 6 ou 8). Tableau MPG : premier
	// contre dernier, tableau fixe ; a 6, les 2 premiers sont exemptes du barrage (3-6, 4-5). 0 si inconnu.
	int playoffContestants = 0;
	// Qualifies retenus : playoffContestants, sinon 2^playoffGameweeks (ancienne hypothese).
	int PlayoffContestants() const { return playoffContestants > 0 ? playoffContestants : (playoffGameweeks > 0 && playoffGameweeks < 31 ? 1 << playoffGameweeks : 0); }

	// Aller simple (gameSettings.isOneWay) : l'attaquant gagne les egalites des deux cotes.
	bool oneWay = false;

	// Calendrier MPG connu : journee reelle -> on joue a domicile. Vide tant que la division
	// n'a pas publie ses affiches.
	std::map<int, bool> homeByGameweek;

	int GameweekCount() const { return lastGameweek >= firstGameweek ? lastGameweek - firstGameweek + 1 : 0; }
	};

struct WMPGOwnedPlayer
	{
	std::string playerId;
	int pricePaid = 0;
	};

// Offre envoyee pour le tour de mercato en cours (pas encore resolue).
struct WMPGPendingBid
	{
	std::string playerId;
	int price = 0;
	std::string date;           // ISO 8601, tel que fourni par la source.
	};

// Etat courant du mercato pour notre equipe.
struct WMPGMercatoState
	{
	int turn = 1;
	int remainingBudget = 500;  // Budget non depense (les offres du tour en cours n'en sont pas deduites).

	std::vector<WMPGOwnedPlayer> ownedPlayers;

	// Joueurs deja achetes par d'autres coachs (indisponibles).
	std::vector<std::string> unavailablePlayerIds;

	// Budget restant de chaque adversaire (mercato de ligue, /teams/division) ; vide si inconnu.
	std::vector<int> opponentBudgets;

	// Nos offres du tour en cours (affichage : comparaison avec les fourchettes calculees).
	std::vector<WMPGPendingBid> pendingBids;

	int PendingBidsTotal() const { int total = 0; for (const WMPGPendingBid& bid : pendingBids) total += bid.price; return total; }
	};

// Tournoi : prix fixes (pas d'encheres), effectif exact et contraintes de l'organisateur.
struct WMPGTournamentRules
	{
	// Seule regle d'effectif de MPG en tournoi (client web, verifie sur des equipes adverses de 10 a 18 joueurs).
	static constexpr int MAXIMUM_SQUAD_SIZE = 18;

	std::map<std::string, int> prices;      // Joueurs eligibles -> prix fixe.
	int playersByClub = 0;                  // 0 : pas de limite.
	int users = 0;                          // Coachs inscrits au premier tour.
	int rounds = 0;                         // Tours a elimination directe (un par journee).
	int startingGameweek = 0;
	std::vector<std::string> constraints;   // Contraintes lisibles (affichage).
	};

// Tout ce dont le pipeline a besoin.
struct WMPGMercatoDataSet
	{
	WMPGLeagueContext league;
	WMPGMercatoState mercato;

	std::vector<WMPGPlayerProfile> players;
	std::map<std::string, WMPGClubProfile> clubs;
	std::vector<WMPGFixture> fixtures;

	std::string sourceDescription;
	std::vector<std::string> warnings;  // Donnees manquantes ou deduites lors du chargement.

	// Journee en cours (ligue avec token ou tournoi rejoint) : preparation et suivi des matchs.
	std::optional<WMPGMatchDay> matchDay;
	// Sans journee : raison connue, affichee par les onglets Preparation et Live (vide : raison generique).
	std::string matchDayMissingReason;

	// Tournoi uniquement.
	std::optional<WMPGTournamentRules> tournament;

	const WMPGClubProfile* FindClub(const std::string& clubId) const;
	const WMPGPlayerProfile* FindPlayer(const std::string& playerId) const;
	std::string GetClubName(const std::string& clubId) const;
	};
