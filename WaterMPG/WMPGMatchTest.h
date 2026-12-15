#pragma once

// Validation du moteur de match sur des matchs termines de l'API :
//   WaterMPG.exe --matchtest <fichier de sortie> <dossier>
//
// Le dossier contient des reponses brutes :
//   - /division/{id}/game-week/{n}/matches (fichiers contenant "divisionMatches") ;
//   - /match-team-formations/division-match/{id}/previous-formations-by-teams
//     (compos d'origine de la journee precedente, fichiers "prev_*.json").
//
// A : compo finale officielle -> bonus par joueur, buts MPG et score.
// B : compo d'origine -> remplacements (compo finale) et score.

#include <string>

int WMPGRunMatchTest(const std::wstring& commandLine);
