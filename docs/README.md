# WaterMPG : documentation fonctionnelle

[Révision r4 — mises conjointes, modèle de concurrence et essai en Premier League](encheres.md)

[Ajouts du 17 décembre 2026 — simulation, validation et post mortem](decision.md)

WaterMPG est une application Windows (C++20, ImGui, framework WaterTools) d'aide à la décision pour
MPG (Mon Petit Gazon). Elle couvre toute la vie d'une ligue :

| Phase                  | Ce que fait WaterMPG                                                                                                                      | Doc détaillée                                |
| ---------------------- | ----------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------- |
| Mercato                | Évalue chaque joueur, estime son prix et la mise conseillée, construit l'effectif optimal sous contrainte de budget                       | [mercato.md](mercato.md)                     |
| Préparation de journée | Prévoit les notes et les buts, simule le match MPG et recommande formation, titulaires, banc, capitaine, remplacements tactiques et bonus | [match.md](match.md)                         |
| Match en direct        | Suit le score de la journée en cours                                                                                                      | [interface.md](interface.md)                 |
| Post mortem            | Rejoue les journées passées : compo réelle, compo de l'optimiseur, oracles et compo optimale                                              | [postmortem-et-cli.md](postmortem-et-cli.md) |

Les données (API MPG, MPGStats, ClubElo, cache disque, corrections manuelles) sont décrites dans
[donnees.md](donnees.md). Le guide de l'interface, fenêtre par fenêtre, est dans [interface.md](interface.md).

## Architecture

```
 API MPG ──┐
 MPGStats ─┼─> WMPGApiDataProvider ──> WMPGMercatoDataSet ──┬─> Évaluateur ─> Modèle de prix ─> Optimiseur d'effectif
 ClubElo ──┘   (+ cache, corrections)   (+ WMPGMatchDay)    │     (mercato : WMPGMercatoEngine)
                                                            │
                                                            └─> Optimiseur de compo ─> WMPGMatchEngine (règles MPG)
                                                                  (préparation, post mortem)
```

- **Collecte** (`WMPGApiDataProvider`, `WMPGClient`, `WMPGCache`, `WMPGStatsSource`, `WMPGClubEloSource`,
  `WMPGCorrections`) : produit un jeu de données neutre (`WMPGMercatoDataSet`) et, en saison, la journée à
  préparer (`WMPGMatchDay`). Les corrections manuelles sont réappliquées après chaque chargement.
- **Modules interchangeables** enregistrés dans le constructeur de `WMPGMercatoEngine` : évaluateurs
  (`matchpoints` par défaut, `weighted`), modèle de prix (`valueOverReplacement`), optimiseurs d'effectif
  (`simulated` par défaut, `knapsack`) et optimiseur de compo (`WMPGMonteCarloLineupOptimizer`). Chacun
  déclare ses paramètres dans un `WMPGParameterSet`, édité dans l'onglet Paramètres et enregistré dans
  `settings.json`. Pour essayer une autre approche, on ajoute une classe et on l'enregistre dans le moteur,
  sans toucher au reste.
- **Moteur de match** (`WMPGMatchEngine`) : applique les règles MPG (remplacements, bonus, buts MPG,
  égalités). Il reproduit 72 scores officiels sur 72 ; voir [match.md](match.md#2-moteur-de-match-wmpgmatchengine).
- **Interface** (`WMPGApplication` et ses panneaux) : l'onglet actif suit la phase de la ligue (Mercato,
  Préparation, Live) ; les calculs longs tournent sur des threads qui travaillent sur des copies.

## Valeurs par défaut

Les valeurs par défaut des paramètres ont été calibrées par backtest (`--modeltest`, `--matchtest`,
`--postmortem`). Chaque document de module donne, pour chaque paramètre, son identifiant exact
(celui de `settings.json`), sa valeur par défaut, sa plage et son effet. Pour comparer deux réglages,
utilise les outils en ligne de commande décrits dans [postmortem-et-cli.md](postmortem-et-cli.md#2-modes-en-ligne-de-commande).

## Fichiers et persistance

Tout est rangé dans `WaterMPGData/`, à côté de l'exécutable :

| Fichier                             | Contenu                                                                                   |
| ----------------------------------- | ----------------------------------------------------------------------------------------- |
| `token.txt`                         | Token MPG (Bearer) copié depuis le navigateur                                             |
| `settings.json`                     | Modules choisis et valeurs des paramètres                                                 |
| `cache/`                            | Réponses brutes de l'API, de MPGStats et de ClubElo, avec durée de validité par ressource |
| `corrections/championnat_<id>.json` | Corrections manuelles de statut ou de poste                                               |
| `WaterMPG.db`                       | Scénarios préparés à la main (Banque de scénarios), nettoyés automatiquement              |
| `window.ini`                        | Position des fenêtres                                                                     |

## Modes en ligne de commande

Sans argument, l'exécutable lance l'interface. Avec un mode en premier argument, il écrit un rapport
texte et se termine :

| Mode            | Usage                                                                       |
| --------------- | --------------------------------------------------------------------------- |
| `--selftest`    | Pipeline du mercato de bout en bout (et journée si une division est donnée) |
| `--mercatotest` | Même chose, puis choix de l'effectif selon le terrain simulé                |
| `--modeltest`   | Backtest des prévisions (modèle de compo ou évaluateur du mercato)          |
| `--matchtest`   | Validation du moteur de match sur des réponses API enregistrées             |
| `--postmortem`  | Analyse post mortem d'une ligue ou d'un tournoi                             |
| `--clubtest`    | Coût d'une paire de titulaires du même club                                 |

La syntaxe complète et des exemples sont dans [postmortem-et-cli.md](postmortem-et-cli.md#2-modes-en-ligne-de-commande).
