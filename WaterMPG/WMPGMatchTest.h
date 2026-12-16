#pragma once

// Validation du moteur de match sur des matchs termines de l'API :
//   WaterMPG.exe --matchtest [fichier de sortie] [dossier]
// (defauts : WaterMPG_matchtest.txt, dossier courant).
//
// Le dossier contient des reponses brutes de l'API (fichiers *.json, tous lus) :
//   - /division/{id} (type "mpg_division") : regle d'egalite (gameSettings.isOneWay) ;
//   - /division/{id}/game-week/{n}/matches (fichiers contenant "divisionMatches") ;
//   - /match-team-formations/division-match/{id}/previous-formations-by-teams
//     (compos d'origine : { equipe: { id: "..._<journee>_<match>_<equipe>" } }).
//
// A : compo finale officielle -> bonus par joueur, buts MPG et score.
// B : compo d'origine -> remplacements (compo finale) et score.
// Puis valeur d'un point de note par poste et liste des egalites decisives contraires a la regle.

#include <string>

int WMPGRunMatchTest(const std::wstring& commandLine);
