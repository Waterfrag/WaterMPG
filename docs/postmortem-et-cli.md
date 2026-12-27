# WaterMPG : post mortem et modes en ligne de commande

[Ajouts du 17 décembre 2026 — simulation, validation et post mortem](decision.md)

Documentation fonctionnelle. Sources : `WMPGPostMortem.{h,cpp}`, `WMPGPostMortemTest.cpp`,
`WMPGPostMortemPanels.cpp` (fenetres), `WMPGSelfTest.{h,cpp}`, `WMPGMatchTest.cpp`, `main.cpp`.

---

## 1. Analyse post mortem

### 1.1 Objectif

Pour chaque journee terminee d'une ligue (ou chaque tour d'un tournoi), mesurer ce qu'on aurait pu
faire avec l'effectif de l'epoque, une fois les notes reelles connues. On compare quatre familles de compos :

| Compo                    | Definition                                                                                                                                                                                                                              |
| ------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Reelle**               | La compo finale effectivement jouee (remplacements appliques), rejouee par le moteur.                                                                                                                                                   |
| **Optimiseur**           | La compo que l'optimiseur de compo (reglages actuels) aurait recommandee la veille, avec les seules donnees connues a ce moment-la, puis rejouee avec les notes reelles (banc, remplacements tactiques, capitaine et bonus compris).    |
| **Oracles** (diagnostic) | L'optimiseur, aide par une information qu'il n'avait pas : *presences* (il sait lesquels de nos joueurs auront une note) et/ou *compo adverse* (il connait la compo finale de l'adversaire). Mesure ce que vaut chaque source d'erreur. |
| **Optimale**             | Pour chaque formation, la meilleure compo possible a posteriori parmi nos joueurs notes ce jour-la (recherche exhaustive).                                                                                                              |

L'analyse est en lecture seule : rien n'est envoye a MPG.

### 1.2 Chargement (`WMPGLoadPostMortem`)

Connexion MPG requise (token). Toutes les lectures passent par le cache partage avec l'application
(cles `auth...` / `public...`) ; en cas d'echec reseau, une copie perimee du cache est utilisee avec
un avertissement.

**Source acceptee** : code de ligue (`URXNFKHM`), `mpg_league_...`, `mpg_division_...` ou `mpg_tournament_...`.

**Ligue** :
1. `/league/{id}` (nom, division de l'utilisateur, sinon la premiere) ou directement `/division/{id}`.
2. Reglages de la division : championnat, capitaine autorise, regle d'egalite (aller simple : l'attaquant
   gagne les egalites ; sinon le domicile).
3. Equipes : noms via `/teams/division/{id}` (repond aussi pour une ligue dont on n'est pas membre),
   a defaut `/team/{id}`.
4. Journees 1 a la journee courante : `/division/{id}/game-week/{n}/matches`. Une journee dont tous les
   matchs sont termines est relue depuis le cache sans limite d'age ; sinon requete. Seuls les matchs
   termines (compos finales notees) sont gardes, avec l'effectif de chaque equipe a cette date.

**Tournoi** : `/tournament/{id}`, notre equipe (`/tournament/{id}/team`), puis pour chaque tour (32 au
plus) notre match (`/round/{r}/my-match` puis `/tournament-match/{id}`), jusqu'au premier tour non
termine. Seul notre match est connu : le "contre tous" se reduit a l'adversaire.

**Equipe analysee** : celle demandee si elle existe, sinon celle de l'utilisateur, sinon la premiere
equipe (ordre des ids).

**Prestations de notre effectif** (pour chaque journee et chaque joueur de l'effectif de l'epoque) :
- joueur present sur une feuille de match de la journee : prestation officielle (note, buts, CSC) ;
  un joueur "en attente" est compte comme n'ayant pas joue ;
- sinon : `/championship-player-stats/{joueur}/{saison}`, match de la journee reelle. En Ligue Super
  (championnat 7), les matchs de la journee LS sont pris dans `/championship-calendar/7`, tous
  championnats reels confondus ;
- poste : celui de la feuille de match la plus proche dans le temps (MPG change certains postes en
  cours de saison), a defaut celui du pool.

**Statuts MPG** : `/championship-players-statuses/...` pour chaque journee reelle jouee (blessures,
suspensions...), utilises par l'optimiseur.

### 1.3 Compo de l'optimiseur (`WMPGRecommendPostMortem`)

`WMPGRecommendPostMortems` calcule plusieurs journees a la fois (une par coeur, coeurs restants partages
entre elles) ; le resultat ne depend pas du nombre de threads.

La journee est reconstituee telle que l'optimiseur l'aurait vue en phase de preparation :
- donnees du championnat tronquees a la veille de la journee reelle (`WMPGTruncateSeason` : notes,
  bilans des clubs, ClubElo) ; postes de l'epoque ;
- disponibilites : statuts MPG publies pour la journee (option *statuts de l'epoque*, sinon tous
  disponibles), puis corrections manuelles du championnat pour cette journee ;
- effectifs de l'epoque (le notre et celui de l'adversaire) ;
- seul bonus disponible : celui reellement joue ce jour-la (le stock de l'epoque est inconnu) ;
- compo d'origine de l'adversaire a la journee precedente (base de la compo adverse probable).

Oracles (diagnostic, CLI seulement) :
- **presences** (`oracle`) : nos joueurs notes ce jour-la ont une probabilite de jouer forcee a 1, les
  autres sont marques absents (`forcedPlayProbability`) ;
- **compo adverse** (`adverse`) : l'optimiseur recoit la compo finale de l'adversaire
  (`opponentKnownLineup`), remplacants deja entres retires du banc, sans remplacements tactiques.
  C'est une borne haute : la compo finale en sait un peu plus que la compo d'origine.

Resultat : compo (titulaires, banc, capitaine, bonus et cible, remplacements tactiques), evaluation
prevue (points attendus, V/N/D, buts), joueurs tenus pour indisponibles, previsions par joueur, impacts.
Pas de recommandation si l'optimiseur echoue ou si la journee reelle est inconnue.

### 1.4 Analyse d'une journee (`WMPGAnalysePostMortem`)

1. **Compos finales** de chaque coach de la journee (`WMPGFinalLineupMatch` : chaque entrant remplace
   un titulaire fictif absent).
2. **Reelle** : notre compo finale contre la compo finale de l'adversaire reel, rejouee par le moteur.
3. **Optimiseur** (si calcule) : la compo recommandee est placee face a la compo finale adverse, avec les
   prestations reelles de notre effectif ; le moteur applique les remplacements comme dans un vrai match
   (titulaire sans note remplace par le banc, remplacements tactiques). *Rotaldo* si un titulaire reste
   sans remplacant.
4. **Optimale par formation** (343, 352, 433, 442, 451, 532, 541, plus 424 si le bonus joue est le 4-2-4) :
   - candidats : nos joueurs notes ce jour-la (effectif + feuille finale), par ligne ;
   - elagage : un joueur domine (note >=, buts >=, CSC <=) par au moins autant de joueurs de sa ligne
     que de places n'est jamais indispensable, il est ecarte ;
   - garde-fou : si le nombre de combinaisons depasse `maxCombinations` (30 000 par formation), on retire
     le moins bon candidat (buts puis note) de la ligne ou cela reduit le plus le nombre de combinaisons ;
   - enumeration de toutes les combinaisons G x D x M x A ; capitaine provisoire = meilleure note ;
     les 12 meilleures sont gardees ;
   - affinage des 12 : tous les capitaines possibles (si le capitaine est autorise) et, pour le McDo+,
     toutes les cibles possibles parmi les titulaires ;
   - pas de banc : seuls des joueurs notes sont alignes ; une ligne sans assez de joueurs notes est
     completee par des Rotaldos (compo marquee incomplete).
   - Bonus : par defaut la compo optimale garde le bonus reellement joue (McDo+ re-cible ; Valise sur la
     meme cible adverse) ; option *sans bonus* : aucun bonus.
5. **Contre tous** : chaque compo (reelle, optimiseur, optimales) est aussi jouee contre la compo
   finale de chaque autre coach de la journee, en gardant notre cote du terrain. Contre l'adversaire
   reel, c'est le score deja calcule.

**Critere "meilleure compo"** (`Better`) : meilleur ecart de buts contre la compo finale de l'adversaire
reel, puis meilleure moyenne d'equipe, puis plus de buts marques. Ce n'est pas le nombre de points :
une compo optimale gagne avec le plus grand ecart possible.

### 1.5 Metriques

Par compo (`WMPGPostMortemScore`) : buts pour, buts contre, points de match (3 / 1 / 0), moyenne
d'equipe (notes finales du moteur).

- **Pts** : points contre l'adversaire reel.
- **Vs tous (pts/match)** : moyenne des points contre la compo finale de chaque coach de la journee
  (adversaire reel compris). Bien moins bruite que les points contre le seul adversaire : c'est la
  metrique a utiliser pour comparer deux reglages.
- **Meilleure formation (a posteriori)** (fenetres) : la compo optimale la meilleure selon `Better`.
- **Optimal a posteriori** (CLI) : maximum des points (resp. du "vs tous") sur les compos optimales des
  differentes formations, pris independamment (le max des points et le max du "vs tous" peuvent venir de
  deux formations differentes).

Fenetres (`WMPGPostMortemPanels.cpp`) : tableau des journees (score, points, moyenne reels ; compo et
points de l'optimiseur ; meilleure compo et points possibles), detail d'une journee (chaque compo,
titulaires, matrice contre chaque coach, V/N/D), statistiques (une ligne par compo : journees, pts par
match, total, V/N/D %, buts, ecart, moyenne ; case *Comparer a tous les coachs* = moyenne "vs tous" au
lieu du seul adversaire ; part de l'optimal atteinte par l'optimiseur et la compo reelle).

### 1.6 Options (`WMPGPostMortemOptions`)

| Option               | Defaut          | Effet                                                        | CLI                                     |
| -------------------- | --------------- | ------------------------------------------------------------ | --------------------------------------- |
| `keepBonus`          | vrai            | compos optimales avec le bonus reellement joue               | `sansbonus` -> faux                     |
| `compareOptimizer`   | vrai (fenetres) | calcule aussi la compo de l'optimiseur                       | `optimiseur` (ou detail/oracle/adverse) |
| `useMpgStatuses`     | vrai            | optimiseur : statuts MPG de l'epoque, sinon tous disponibles | `tousdispo` -> faux                     |
| `maxCombinations`    | 30 000          | plafond de combinaisons par formation (garde-fou)            | -                                       |
| oracle presences     | faux            | voir 1.3                                                     | `oracle`                                |
| oracle compo adverse | faux            | voir 1.3                                                     | `adverse`                               |

Les corrections manuelles du championnat s'appliquent toujours a l'optimiseur.

### 1.7 Limites connues

- Contre un autre coach que l'adversaire reel, un bonus vise (Valise) pointe un joueur de l'adversaire
  d'origine : il reste sans effet (pour notre Valise comme pour la sienne).
- Le stock de bonus de l'epoque est inconnu : l'optimiseur n'a que le bonus reellement joue.
- La compo adverse est la compo finale (remplacements appliques), pas la compo d'origine.
- Tournoi : seul notre match de chaque tour est charge.

---

## 2. Modes en ligne de commande

Aiguillage (`main.cpp`) : le **premier argument** designe le mode (comparaison exacte). Chaque mode
ecrit un rapport texte dans le fichier de sortie (args[2]) et l'executable se termine avec le code 0,
meme en cas d'erreur (l'erreur est ecrite dans le rapport : `ERREUR :` ou `ECHEC :`). Sans mode,
l'application graphique demarre.

Fichiers communs (dossier `WaterMPGData` a cote de l'executable) : `token.txt` (token MPG enregistre
par l'application, facultatif sauf pour `--postmortem`), `cache/` (reponses brutes de l'API),
`settings.json` (reglages de l'application, lus par `--postmortem`).

Les arguments sont positionnels au debut, puis des options `mot`, `cle=valeur` ou `prefixe:id=valeur`.
Valeurs numeriques : `_wtoi`/`_wtof` (texte invalide -> 0) pour la plupart ; `std::stod` pour
`param:`, `gkmarge=` et `set=` (texte invalide -> erreur, rapport `ERREUR`/`ECHEC`).

### 2.1 `--selftest` : pipeline du mercato

```
WaterMPG.exe --selftest <sortie> [championnat] [coachs] [competition] [equipe] [journee] [options...]
```

| Position            | Defaut                  | Sens                                                                                                                                                            |
| ------------------- | ----------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| args[2] sortie      | `WaterMPG_selftest.txt` | fichier rapport                                                                                                                                                 |
| args[3] championnat | 1                       | id MPG du championnat (ex. 4 = Ligue 2, 6 = LDC, 7 = Ligue Super)                                                                                               |
| args[4] coachs      | 8                       | nombre de coachs (mercato sans division seulement)                                                                                                              |
| args[5] competition | aucune                  | `mpg_division_...` (ligue reelle), `-` (aucune), `tournoi` (tournoi simule du championnat), `mpg_tournament_...` (tournoi reel, championnat lu dans le tournoi) |
| args[6] equipe      | -                       | `mpg_team_...` (pris seulement s'il commence par `mpg_team`)                                                                                                    |
| args[7] journee     | -                       | tout mot sans `=` ni `:` -> saison en cours (`divisionStatus` 4, la journee est chargee) ; `live` -> journee en direct                                          |

Options (n'importe ou) :

| Option                  | Effet                                                                                                                        |
| ----------------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `knapsack`              | optimiseur d'effectif de base seul (rapide) au lieu des formations simulees                                                  |
| `precise`               | formations simulees avec 1500 simulations et 8 journees                                                                      |
| `base:<id>=<v>`         | parametre de l'optimiseur de base (ex. `base:budget.maxCredits.G=45`)                                                        |
| `sim:<id>=<v>`          | parametre de l'optimiseur simule (ex. `sim:risk.aversion=1`)                                                                 |
| `eval:<id>=<v>`         | parametre de l'evaluateur (ex. `eval:data.luckRemoval=0`)                                                                    |
| `exclure=<nom\|numero>` | joueur exclu du mercato (achete par un adversaire) : nom de famille exact ou numero MPG (`mpg_championship_player_<numero>`) |
| `joueur=<nom>`          | diagnostic detaille d'un joueur (nom de famille exact) : matchs, statuts MPG publies N et N-1 (B, S, I, A, R), matchs N-1 retires |
| `explain`               | optimiseur de compo : explication des formations                                                                             |
| `analyse` | analyse de ligue (fenêtre Analyse de ligue) imprimée dans le rapport, si une journée est chargée : classement prévisionnel, affiches des deux prochaines journées, compos estimées de la première journée simulée |
| `saisons=<n>` | avec `analyse` : nombre de saisons simulées (défaut 1000) |
| `compo:<id>=<v>`        | parametre de l'optimiseur de compo (ex. `compo:maxPlayProbability=0.9`), applique aussi au calcul de reference |
| `threads=<n>`           | threads de la comparaison `base:` / `sim:` / `exclure=` (defaut 1)                                                           |
| `gkmarge=<v>`           | optimiseur de compo : parametre `opponentKeeperMargin`                                                                       |

Rapport : source des donnees, periode, coachs, budget ; avertissements ; lignes `[dernier match]` (evenement du dernier match du club : sortie sur blessure, carton rouge, second jaune, jaune qui suspend, avec journee, minute, date, et statut retenu ou statut MPG / Betinf qui prime) ; lignes `[betinf]` (chaque entree Betinf rapprochee : joueur, club, statut MPG, marqueur, blessure, date de mise a jour, date du dernier match joue, et `applique` / `MPG prime` / `a rejoue, ignore`) ; top 15 par poste (note, titu,
buts, calendrier, fiabilite, valeur juste, prix de marche, mises min/cible/max, disponibilite) ; test
d'aller-retour de la configuration ; effectif optimal (faisabilite, cout, depenses par poste,
alternatives, choix et mises). Avec `base:`, `sim:` ou `exclure=` : comparaison equitable avec le
mercato par defaut (memes effectifs de reference, Saison, `journees=`/`sims=`), perte attendue des
encheres. Si une journee est chargee : phase, adversaire, bonus disponibles, compo enregistree, match en
direct rejoue par le moteur, optimisation de compo (previsions par joueur, impacts, formations, bonus,
compo recommandee, variantes, compo enregistree evaluee, compo probable adverse) ; prediction du
match en direct (panneau Live) sur l'etat actuel, a une mi-temps simulee (notes connues rendues
provisoires a 45') et avant match (aucune prestation connue).

Exemples :
```
WaterMPG.exe --selftest out.txt 4 8
WaterMPG.exe --selftest out.txt 4 8 mpg_division_UN7SUHAP_1_4 mpg_team_UN7SUHAP_1_4_3 live
WaterMPG.exe --selftest out.txt 6 8 - - - exclure=220160 base:budget.maxCredits.G=45
```

### 2.2 `--mercatotest` : choix de l'effectif selon le terrain simule

```
WaterMPG.exe --mercatotest <memes arguments que --selftest> [sims=N] [journees=N]
```

Meme rapport que `--selftest`, puis chaque effectif candidat de l'optimiseur "formations simulees" est
rejoue contre les memes effectifs de reference sous 4 hypotheses : `Dom AR`, `Ext AR` (toujours a
domicile / a l'exterieur, aller-retour), `Saison AR`, `Saison AS` (calendrier reel sinon alterne ;
AR : le domicile gagne les egalites, AS : l'attaquant). Tableau candidat x hypothese (points de match
par journee), bruit estime, puis pour chaque verite (Saison AR, Saison AS) le cout de choisir l'effectif
sous chaque hypothese. `sims=` (defaut 3000) simulations par match, `journees=` (defaut 8, borne par la
saison). Exige l'optimiseur simule (pas `knapsack`).

```
WaterMPG.exe --mercatotest out.txt 4 8 - sims=3000 journees=8
```

### 2.3 `--modeltest` : backtest des previsions

```
WaterMPG.exe --modeltest <sortie> [championnat] [mpg_division_... ...] [periode=a-b ...] [depuis=N] [jusqu=N]
             [set=nom;id=valeur;... ...] [detail] [evaluateur] [horizon=N]
```

| Argument                                 | Defaut                   | Sens                                                                                                                           |
| ---------------------------------------- | ------------------------ | ------------------------------------------------------------------------------------------------------------------------------ |
| args[2] sortie                           | `WaterMPG_modeltest.txt` |                                                                                                                                |
| args[3] championnat                      | 4                        |                                                                                                                                |
| `mpg_division_...` (a partir de args[4]) | -                        | ligues dont les compos d'origine (avant remplacements) servent de compos jouees au backtest du modele de compo                 |
| `periode=a-b`                            | -                        | journees reelles a..b (plusieurs possibles ; `periode=a` : jusqu'a la derniere journee jouee)                                  |
| `depuis=N` / `jusqu=N`                   | 4 / 0                    | periode unique si aucune `periode=` (0 = derniere jouee)                                                                       |
| `set=nom;id=v;...`                       | `defauts`                | jeu de parametres (plusieurs possibles). Avec des `set=`, seuls ces jeux sont lances : ajouter `set=defauts` pour la reference |
| `detail`                                 | -                        | rapport complet de chaque jeu meme s'il y en a plusieurs (sinon une ligne de resume par periode et par jeu)                    |
| `evaluateur`                             | -                        | backtest de l'evaluateur du mercato au lieu de l'optimiseur de compo                                                           |
| `horizon=N`                              | 5                        | evaluateur : fenetre de N journees a partir de chaque journee                                                                  |

Les parametres de `set=` sont ceux de l'optimiseur de compo (Monte Carlo, valeurs par defaut + jeu ;
`settings.json` n'est pas lu) ou de l'evaluateur en mode `evaluateur`. Pour chaque journee reelle, la
saison est tronquee a la veille ; le statut de chaque joueur est celui de la liste MPG publiee avant la journee (historique des statuts ; avant le 2026-12-20 tous les joueurs etaient supposes disponibles, ce qui gonflait le Brier de presence : Ligue 1 0,156 -> 0,106). Rapport : EQM des scores de clubs (vs constante), biais / EQ / pente
des notes prevues, ratio buts reels / prevus, par ligne ; lignes `MATCH;J;date;dom;ext;prevu dom;prevu ext;buts dom;buts ext`.

```
WaterMPG.exe --modeltest out.txt 4 mpg_division_UN7SUHAP_1_4 periode=4-10 periode=11-15 set=defauts set=a;ratingShrinkMatches=10
WaterMPG.exe --modeltest out.txt 4 evaluateur periode=4-10 horizon=5
```

### 2.4 `--matchtest` : validation du moteur de match

```
WaterMPG.exe --matchtest <sortie> [dossier]
```

`dossier` (defaut : dossier courant) contient des reponses brutes de l'API (`*.json`) :
`/division/{id}` (regle d'egalite), `/division/{id}/game-week/{n}/matches` (fichiers avec
`divisionMatches`) et `/match-team-formations/division-match/{id}/previous-formations-by-teams`
(compos d'origine). Rapport : A. depuis la compo finale officielle (scores exacts, bonus par joueur,
buts MPG) ; B. depuis la compo d'origine (remplacements -> compo finale, score) ; valeur d'un point de
note par ligne ; egalites decisives ; details des ecarts.

### 2.5 `--postmortem` : analyse post mortem

```
WaterMPG.exe --postmortem <sortie> <competition> [equipe] [sansbonus] [optimiseur] [tousdispo] [detail] [oracle] [adverse] [param:<id>=<valeur> ...]
```

| Argument            | Sens                                                                                                                                                          |
| ------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| args[2] sortie      | defaut `WaterMPG_postmortem.txt`                                                                                                                              |
| args[3] competition | code de ligue, `mpg_league_...`, `mpg_division_...` ou `mpg_tournament_...`                                                                                   |
| args[4] equipe      | `mpg_team_...` analysee, si ce n'est ni un mot-cle ni un `param:` ; inconnue ou absente : premiere equipe de la ligue (ordre des ids ; en tournoi : la notre) |
| `sansbonus`         | compos optimales sans bonus                                                                                                                                   |
| `optimiseur`        | rejoue la compo de l'optimiseur de compo (charge le detail de tous les joueurs du championnat, en cache ensuite)                                              |
| `tousdispo`         | optimiseur sans les statuts MPG de l'epoque                                                                                                                   |
| `detail`            | = optimiseur + prevision de chaque joueur de notre effectif                                                                                                   |
| `oracle`            | = optimiseur + oracle des presences                                                                                                                           |
| `adverse`           | = optimiseur + oracle de la compo adverse                                                                                                                     |
| `param:<id>=<v>`    | surcharge un parametre de l'optimiseur de compo (apres `settings.json`)                                                                                       |

Mots-cles et `param:` dans n'importe quel ordre a partir de args[4]. Token requis.

Rapport :
- en-tete : competition, nombre de journees, equipe analysee, championnat, saison, avertissements ;
  parametres surcharges ; volume des donnees du championnat ; statuts utilises et nombre de corrections ;
- par journee : `J<n> (reelle J<r>) contre <adversaire>`, joueurs notes / effectif, temps de calcul,
  score MPG officiel ; puis une ligne par compo :
  `<compo> buts pour - buts contre (ecart) moy <moyenne> pts <points> | vs tous <pts/match>` et ses
  titulaires (note, buts, capitaine `(C)` ; pour l'optimiseur, onze final avec `[pour X]` sur les
  entrants). Bloc optimiseur : prevision (points, V/N/D, buts, temps), indisponibles, banc et bonus,
  remplacements tactiques prevus ; avec `detail`, une ligne par joueur : P(jouer), note prevue +- ecart,
  buts, note saison/recente, matchs joues, N-1, echantillon, facteur de statut, impact, note reelle ;
- resume (journees ou l'optimiseur a ete calcule) :
  `Sur N journee(s) : compo reelle X pts, optimiseur Y pts, optimal a posteriori Z pts` et la ligne
  machine `VS;journees;pts reel;pts optimiseur;pts optimal;vs tous reel;vs tous optimiseur;vs tous optimal;ecart de buts optimiseur`
  (les "vs tous" sont des sommes des moyennes par journee) ;
- temps de chargement.

```
WaterMPG.exe --postmortem out.txt mpg_division_UN7SUHAP_1_4 mpg_team_UN7SUHAP_1_4_3 detail
WaterMPG.exe --postmortem out.txt URXNFKHM mpg_team_... optimiseur oracle param:maxPlayProbability=0.92
WaterMPG.exe --postmortem out.txt mpg_division_... mpg_team_... adverse sansbonus
```

### 2.6 `--clubtest` : paire de titulaires du meme club

```
WaterMPG.exe --clubtest [sortie] [tirages]
```

Sortie par defaut `WaterMPG_clubtest.txt`, 100 000 tirages par cas. Mesure le cout en points de match
d'une paire de titulaires du meme club (`WMPGMeasureSameClubPairs`).
