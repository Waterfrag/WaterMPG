#pragma once

// WMPGPlayerPosition : poste MPG d'un joueur, utilise dans tout le pipeline (sert aussi d'indice
// des tableaux par poste, voir WMPGPositionIndex). Les donnees des joueurs elles-memes sont dans
// WMPGMercatoData.h (WMPGPlayerProfile, WMPGClubProfile, WMPGFixture).

enum class WMPGPlayerPosition
	{
	Goalkeeper,
	Defender,
	Midfielder,
	Forward
	};
