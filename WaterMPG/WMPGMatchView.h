#pragma once

// Affichage partage d'une equipe d'un match calcule par WMPGMatchEngine (match en
// direct, match passe de l'analyse post mortem) : notes, bonus, buts, remplacements.

#include "WMPGMatchModel.h"

#include <string>

class WMPGAppState;
struct WMPGLivePrediction;
struct WMPGMatchRules;

// Cliquer sur un joueur le selectionne dans state (s'il est dans les donnees chargees).
// prediction (match en cours) : estimations en bleu clair pour les joueurs dont la prestation n'est pas
// definitive (note et note finale attendues, buts reels et MPG attendus) et colonne P(but).
void WMPGDrawMatchTeam(const char* id, const WMPGTeamResult& team, const WMPGTeamSheet& sheet, const WMPGMatch& match,
	const std::string& teamName, WMPGAppState& state, const WMPGLivePrediction* prediction = nullptr,
	const WMPGMatchResult* estimated = nullptr, const WMPGMatchRules* rules = nullptr);
// estimated (match en cours) : resultat du moteur avec notes reelles + notes estimees des joueurs en attente ;
// la colonne But MPG en est tiree, avec en infobulle la note finale comparee a chaque ligne adverse.
