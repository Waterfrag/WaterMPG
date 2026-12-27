#pragma once

// Historique recent d'un joueur : ses matchs des deux dernieres saisons mis bout a bout, sur une fenetre glissante
// de journees, chacun pondere par son anciennete (decroissance exponentielle) :
//
//   poids = 2^(-i / h) si i < fenetre, 0 sinon ; i = anciennete en journees (0 : derniere journee jouee), h = demi-vie.
//
// L'anciennete compte toutes les journees, que le joueur ait joue ou non ; les journees de la saison precedente suivent
// celles de la saison en cours. En debut de saison la saison precedente pese donc presque tout, puis de moins en moins
// a mesure que les journees passent, sans reglage a changer.
//
// Utilise par l'evaluateur du mercato (WMPGEvaluationContext) et par l'optimiseur de compo.

#include "WMPGMercatoData.h"

#include <functional>
#include <vector>

struct WMPGMatchHistorySettings
	{
	int window = 30;                // Journees prises en compte.
	double halfLife = 20.0;         // Journees au bout desquelles un match compte moitie moins (0 : pas de decroissance).
	bool statusHistory = true;      // Absences d'apres les statuts MPG publies avant chaque journee.
	};

struct WMPGMatchHistoryEntry
	{
	const WMPGPlayerMatchStats* match = nullptr;    // Pointe dans le profil du joueur.
	bool previousSeason = false;
	int age = 0;
	double weight = 0.0;
	int absence = 0;                // 4 blesse, 5 suspendu, 0 disponible.
	};

struct WMPGMatchHistory
	{
	// Matchs connus de la fenetre, du plus recent au plus ancien.
	std::vector<WMPGMatchHistoryEntry> entries;

	// Sommes ponderees. Les journees manquees sur blessure ou suspension ne comptent pas dans available :
	// elles ne disent rien de la place du joueur dans l'equipe.
	double available = 0.0;         // Matchs du club ou il etait disponible.
	double started = 0.0;           // Titularisations.
	double substituted = 0.0;       // Entrees en jeu notees.
	double played = 0.0;            // Matchs notes.
	double ratingSum = 0.0;
	double goals = 0.0;
	double penaltyGoals = 0.0;
	double assists = 0.0;

	// Nombres de matchs dans la fenetre, sans ponderation (affichage).
	struct SeasonCount { double available = 0.0, played = 0.0; int injured = 0, suspended = 0; };
	SeasonCount current, previous;
	};

// Derniere journee avec un resultat (0 : saison pas commencee).
int WMPGLastPlayedGameweek(const std::vector<WMPGFixture>& fixtures);

// Absence d'un match : raison MPG du match (4 blesse, 5 suspendu), sinon (statusHistory) statut publie avant la journee
// (2 blesse, 3 suspendu) si le joueur n'a pas joue. match peut etre nul (match inconnu). 0 : disponible.
int WMPGMatchAbsence(const WMPGPlayerSeasonStats& season, int gameweek, const WMPGPlayerMatchStats* match, bool statusHistory);

// ignored (facultatif) : journees de la saison en cours a ne pas compter (match pas encore joue).
WMPGMatchHistory WMPGBuildMatchHistory(const WMPGPlayerProfile& player, int lastPlayedGameweek, const WMPGMatchHistorySettings& settings,
	const std::function<bool(int)>& ignored = {});
