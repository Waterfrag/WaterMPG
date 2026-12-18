#pragma once

// Championnats reels de la competition chargee : classement calcule depuis les matchs joues, puis, au clic
// sur un club, son detail dans la meme fenetre (bilan domicile / exterieur, forme, prochains matchs, effectif
// avec les statistiques de chaque joueur et les previsions de l'evaluateur). Lecture seule.

#include <WUIPanel.h>

#include <string>

class WMPGAppState;

class WMPGChampionshipPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGChampionshipPanel(WMPGAppState& state);

	protected:
		void DrawContent() override;

	private:
		WMPGAppState& m_state;

		int m_generation = -1;          // dataGeneration des donnees affichees.
		int m_championship = 0;         // Championnat reel affiche (Ligue Super : un par championnat).
		std::string m_club;             // Club detaille (vide : aucun).
		bool m_previousSeason = false;  // Statistiques des joueurs : saison precedente.
	};
