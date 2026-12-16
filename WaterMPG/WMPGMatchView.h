#pragma once

// Affichage partage d'une equipe d'un match calcule par WMPGMatchEngine (match en
// direct, match passe de l'analyse post mortem) : notes, bonus, buts, remplacements.

#include "WMPGMatchModel.h"

#include <string>

class WMPGAppState;

// Cliquer sur un joueur le selectionne dans state (s'il est dans les donnees chargees).
void WMPGDrawMatchTeam(const char* id, const WMPGTeamResult& team, const WMPGTeamSheet& sheet, const WMPGMatch& match,
	const std::string& teamName, WMPGAppState& state);
