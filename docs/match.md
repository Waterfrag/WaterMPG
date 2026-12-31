# WaterMPG — Moteur de match, modèle de prévision et optimiseur de compo

Ce document décrit le fonctionnement de la partie « match » de WaterMPG :

| Fichier                                 | Rôle                                                                                                                       |
| --------------------------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| `WMPGMatchModel.{h,cpp}`                | Modèle neutre d'un match MPG : feuilles de match, prestations réelles, résultat.                                           |
| `WMPGMatchEngine.{h,cpp}`               | Moteur de match : applique les règles MPG (remplacements, bonus, buts MPG, score).                                         |
| `WMPGLineupOptimizer.h`                 | Interface de l'étape « préparation de match » (entrée, plan proposé).                                                      |
| `WMPGMonteCarloLineupOptimizer.{h,cpp}` | Optimiseur Monte Carlo : prévisions, simulation, recherche de la compo et du bonus ; outils `--modeltest` et `--clubtest`. |
| `WMPGMatchTest.{h,cpp}`                 | Outil `--matchtest` : validation du moteur sur les matchs officiels terminés.                                              |

---

## 1. Modèle de match (`WMPGMatchModel.h`)

Un `WMPGMatch` contient :

- `players` : tous les joueurs des deux équipes (titulaires, remplaçants), référencés partout par leur **index** dans ce tableau (le moteur est appelé des centaines de milliers de fois par la simulation, il doit rester léger) ;
- `home`, `away` : les deux feuilles de match (`WMPGTeamSheet`) ;
- `tieBreak` : qui gagne un duel à égalité de note (voir 2.5).

Prestation d'un joueur (`WMPGMatchPlayer`) : `state` = `Played` (note connue, éventuellement provisoire), `DidNotPlay` (son match est terminé sans note, ou blessé / suspendu), `Pending` (son match n'a pas encore eu lieu) ; `rating`, `goals`, `ownGoals`.

Feuille de match (`WMPGTeamSheet`) :

- `composition` : « 343 », « 352 », « 433 », « 442 », « 451 », « 532 », « 541 » (formations standard) ou « 424 » (avec le bonus 4-2-4). Une formation valide = 3 chiffres de 1 à 6 totalisant 10 joueurs de champ ;
- `starters` : 11 cases dans l'ordre MPG (gardien, défenseurs, milieux, attaquants), -1 = case vide ;
- `bench` : remplaçants (7 au plus, dont un gardien), dans l'ordre de priorité ;
- `captain` ; `tacticalSubs` (titulaire, remplaçant, seuil : le remplaçant entre si la note du titulaire est **strictement inférieure** au seuil) ;
- `liveSubstitutes` / `liveSubs` : ligues à remplacements en direct ;
- `bonus`, `bonusTarget` (McDo+ : notre joueur ; Valise : joueur adverse visé).

Bonus MPG (`WMPGBonus`, nom API entre parenthèses) :

| Bonus           | API                 | Effet                                                           |
| --------------- | ------------------- | --------------------------------------------------------------- |
| Valise à Nanard | `removeGoal`        | Annule le but (MPG d'abord, sinon réel) du joueur adverse visé. |
| McDo+           | `boostOnePlayer`    | +1 à un joueur (non cumulable avec le capitaine).               |
| Suarez          | `nerfGoalkeeper`    | -1 au gardien adverse.                                          |
| Zahia           | `boostAllPlayers`   | +0,5 à chacun de ses joueurs (gardien compris).                 |
| Miroir          | `mirror`            | Retourne le bonus adverse contre lui.                           |
| Tonton Pat'     | `blockTacticalSubs` | Bloque les remplacements tactiques adverses.                    |
| 4-2-4           | `fourStrikers`      | Autorise la formation 4-2-4.                                    |
| Cheat Code      | `nerfAllPlayers`    | -0,5 à chaque joueur de champ adverse.                          |

Résultat (`WMPGMatchResult`) : pour chaque équipe, la compo finale (11 `WMPGLineupEntry` avec origine — titulaire, remplacement tactique, remplacement live, remplacement d'absent, Rotaldo —, note, détail des bonus, buts réels comptés / annulés, but MPG, lignes franchies), le bonus effectif, les buts réels, MPG, CSC, arrêts, annulations Valise, le score, la moyenne d'équipe et les événements texte. `Points(homeSide)` : 3 victoire, 1 nul, 0 défaite.

---

## 2. Moteur de match (`WMPGMatchEngine`)

Les règles proviennent de l'article officiel « MPG : Toutes les règles à connaître » (ligue1.com, 2026), complétées et **vérifiées sur 72 matchs officiels terminés (72/72 scores exacts, voir `--matchtest`)**. Elles ne doivent pas être modifiées sans revalidation. `Play(match, withEvents)` est `const` et sans état : il peut être appelé en parallèle depuis plusieurs threads ; `withEvents = false` supprime le texte (simulation).

### 2.1 Ordre d'application

1. **Bonus effectifs (Miroir).** Si une équipe joue Miroir :
   - adversaire sans bonus ou Miroir : rien (deux Miroirs s'annulent) ;
   - adversaire 4-2-4 : la formation reste en place, le Miroir est perdu ;
   - adversaire McDo+ : le McDo+ est perdu (sa cible est un joueur adverse), le Miroir aussi ;
   - autre bonus : le porteur du Miroir récupère le bonus adverse, l'adversaire le perd (la cible reste celle de la feuille du porteur du Miroir).
2. **Compo finale de chaque équipe** (Tonton Pat' adverse : remplacements tactiques bloqués).
   1. Titulaires ayant une note (ou en attente de leur match).
   2. *Ligue à remplacements live* (`isLiveSubstitutesEnabled`) : **pas de remplacement automatique ni tactique** ; seuls les remplacements live du coach s'appliquent, dans l'ordre (au plus 2 face à un Tonton Pat', les suivants sont ignorés), avec le malus de poste ; un entrant qui n'a pas joué donne un Rotaldo ; **un titulaire absent non remplacé devient un Rotaldo**.
   3. Sinon, *titulaire absent* : on cherche dans l'ordre
      - le remplaçant prévu pour lui dans les remplacements tactiques (quel que soit son poste, malus -1 par poste d'écart),
      - le banc du même poste,
      - le banc des postes inférieurs (attaquant → milieu → défenseur), **-1 par ligne descendue**,
      - jamais un gardien pour un joueur de champ, ni un joueur de champ pour le gardien ;
      - à défaut : **Rotaldo** (note 2,5).
      Un candidat dont le match n'a pas encore eu lieu met la case « en attente » : on ne descend pas aux postes inférieurs (un autre candidat de la même étape qui a joué peut toutefois être pris).
   4. *Remplacements tactiques* (sauf Tonton Pat' adverse) : dans l'ordre de la feuille, **5 au plus** ; seulement sur un titulaire d'origine de champ qui a joué et dont la note (malus compris) est strictement sous le seuil. Le remplaçant doit être libre et avoir joué : **s'il n'a pas joué, le titulaire reste**. Malus -1 par poste d'écart.
3. **Notes finales** : note + bonus.
   - bonus de défense : +0,5 par défenseur **titulaire d'origine** à 4 défenseurs, +1 à 5 défenseurs (un remplaçant ne l'hérite pas) ;
   - capitaine : +0,5 (jamais le gardien ; annulé si McDo+ vise le capitaine ; perdu s'il est remplacé) ;
   - McDo+ +1 (cible), Zahia +0,5 (tous, gardien compris), Suarez adverse -1 (gardien), Cheat Code adverse -0,5 (joueurs de champ) ;
   - Rotaldo : note forfaitaire 2,5, aucun bonus ;
   - moyenne d'équipe (joueurs en attente exclus).
4. **Moyenne de chaque ligne** (notes finales, joueurs en attente exclus, Rotaldos compris).
5. **Buts.**
   - Buts réels et CSC de chaque joueur sur le terrain (les CSC comptent pour l'adversaire).
   - **But MPG** : un joueur de champ **sans but réel** et de note finale **≥ 5** tente de franchir chaque ligne adverse de son chemin :
     - défenseur : attaque, milieu, défense, gardien ;
     - milieu : milieu, défense, gardien ;
     - attaquant : défense, gardien.
     Il franchit une ligne si sa note courante est strictement supérieure à la moyenne de la ligne ; après la première ligne franchie sa note courante baisse de 1, puis de 0,5 après chacune des suivantes. Une ligne adverse sans joueur noté (tous en attente) est franchie d'office. Il marque s'il franchit tout le chemin.
   - **Égalité** (note courante = moyenne de la ligne) : **l'équipe à domicile passe toujours ; l'équipe à l'extérieur seulement si `tieBreak == Attacker`** (ligue aller simple `gameSettings.isOneWay`, « Ligue Express », terrain neutre, et tournoi). Vérifié sur les 72 matchs.
   - **CSC Rotaldo** : 1 CSC par tranche de 3 Rotaldos, 3 au plus.
6. **Annulations.**
   - **Arrêt MPG** : si le gardien adverse (note finale, Suarez compris ; ni Rotaldo ni en attente) a **≥ 8**, il annule **un but MPG** (le premier dans l'ordre des cases). **Les buts réels comptent** (l'article parle d'un but réel annulé, mais les matchs officiels gardent tous les buts réels).
   - **Valise** : vise un joueur adverse et annule **son but MPG s'il en a un, sinon un de ses buts réels**. Sans cible connue : premier but MPG de la compo, sinon premier but réel.
7. **Score** = buts réels + buts MPG + CSC adverses + CSC Rotaldo adverses.

### 2.2 Règles paramétrables (`WMPGMatchRules`)

Les valeurs par défaut sont celles de MPG (validées). L'optimiseur n'en change que pour ses diagnostics (`explainFormations` : bonus de défense à 0).

| Champ                                       | Défaut    | Signification                                                                        |
| ------------------------------------------- | --------- | ------------------------------------------------------------------------------------ |
| `rotaldoRating`                             | 2,5       | Note d'un Rotaldo.                                                                   |
| `defenseBonus4` / `defenseBonus5`           | 0,5 / 1,0 | Bonus par défenseur titulaire à 4 / 5 défenseurs.                                    |
| `captainBonus`                              | 0,5       | Bonus du capitaine.                                                                  |
| `boostOnePlayer`                            | 1,0       | McDo+.                                                                               |
| `boostAllPlayers`                           | 0,5       | Zahia.                                                                               |
| `boostAllIncludesGoalkeeper`                | vrai      | Zahia s'applique au gardien.                                                         |
| `nerfGoalkeeper`                            | -1,0      | Suarez.                                                                              |
| `nerfAllPlayers`                            | -0,5      | Cheat Code (joueurs de champ).                                                       |
| `keeperSaveRating`                          | 8,0       | Note du gardien pour un Arrêt MPG.                                                   |
| `maxKeeperSaves`                            | 1         | Buts annulés au plus par l'Arrêt MPG.                                                |
| `keeperSaveCancelsRealGoal`                 | faux      | L'Arrêt annule un but réel au lieu d'un but MPG (faux d'après les matchs officiels). |
| `mpgGoalMinimumRating`                      | 5,0       | Note finale minimum pour tenter un but MPG.                                          |
| `firstLineMalus` / `nextLineMalus`          | 1,0 / 0,5 | Baisse de la note courante après la 1re ligne franchie / chacune des suivantes.      |
| `rotaldosPerOwnGoal` / `maxRotaldoOwnGoals` | 3 / 3     | CSC Rotaldo.                                                                         |
| `maxTacticalSubs`                           | 5         | Remplacements tactiques au plus.                                                     |
| `liveSubsAllowedAgainstTontonPat`           | 2         | Remplacements live pris en compte face à un Tonton Pat'.                             |
| `positionStepPenalty`                       | 1,0       | Malus par poste d'écart d'un remplaçant.                                             |
| `valiseCancelsMpgGoalFirst`                 | vrai      | Valise sans cible : but MPG d'abord.                                                 |

---

## 3. Optimiseur de compo Monte Carlo

### 3.1 Entrée et sortie

Entrée (`WMPGLineupInput`) : jeu de données (joueurs, clubs, matchs réels, ClubElo), journée MPG (`WMPGMatchDay` : notre équipe, l'adversaire, domicile/extérieur, règle d'égalité, capitaine disponible, tournoi, compo enregistrée, compo précédente de l'adversaire, stock de bonus, matchs suivants de la ligue), et :

| Option              | Effet                                                                                                                      |
| ------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| `simulations`       | > 0 : remplace le paramètre `simulations`.                                                                                 |
| `bonusGainsOnly`    | Évaluation rapide : meilleure formation (non affinée) et gain de chaque bonus seulement (utilisée pour les matchs futurs). |
| `quick`             | Évaluation d'un effectif (mercato) : une seule formation affinée, sans distributions ni impact par joueur.                 |
| `explainFormations` | Diagnostic : décomposition des formations affinées dans `plan.messages`.                                                   |
| `cancelRequested`   | Annulation (le plan rendu est alors invalide).                                                                             |

Sortie (`WMPGLineupPlan`) : compo recommandée (bonus compris) et son évaluation (points attendus, V/N/D, buts pour/contre réels et MPG, distribution de la « note de match »), évaluation sans bonus, classement des formations, options de bonus (gain, gain requis, gains futurs, recommandé ou non), évaluation de la compo enregistrée sur MPG (avec et sans son bonus), compo prévue de l'adversaire, prévisions de tous les joueurs (avec la distribution simulée de leurs notes), impact de chacun de nos joueurs, messages.

`Optimize` est `const` et n'a aucun état partagé (générateur aléatoire et `WMPGMatch` propres à chaque appel) : il peut tourner dans un thread de calcul, tant que les paramètres ne sont pas modifiés pendant ce temps.

### 3.2 Force des clubs et score attendu des matchs réels

Moyenne du championnat : `m` = buts par équipe et par match sur les matchs joués (1,3 s'il n'y en a pas).

**Avec ClubElo** (`eloScale` > 0 et au moins la moitié des clubs notés) :

- `d` = (Elo du club − Elo moyen) / 100 (0 pour un club sans note) ;
- a priori : attaque `A = exp(eloScale · d)`, défense `D = exp(−eloScale · d)`, normalisés à une moyenne de 1 ;
- sur les matchs joués : buts attendus `m · A_dom · D_ext · homeGoalFactor` (domicile) et `m · A_ext · D_dom · awayGoalFactor` (extérieur), cumulés par club avec les buts réels ;
- force finale, avec `k = eloShrinkMatches` et le pseudo-compte `p = k · m · A` (resp. `k · m · D`) :
  `buts marqués/match = m · A · (marqués + p) / (attendus + p)`, idem pour les buts encaissés.

**Sans ClubElo** : `buts marqués/match = (marqués + k · m) / (matchs + k)` avec `k = clubShrinkMatches` (idem encaissés).

**Score attendu** d'un match réel de la journée :
`λ_dom = attaque_dom × défense_ext / m × homeGoalFactor`, `λ_ext = attaque_ext × défense_dom / m × awayGoalFactor`.

### 3.3 Prévision d'un joueur

Sont pris en compte les matchs **terminés** du détail match par match ; les matchs manqués sur **blessure ou suspension** sont retirés du calcul (comptés à part).

**Probabilité d'avoir une note.**

1. Matchs pris en compte : fenêtre glissante des `historyWindow` dernières journées, saison précédente à la suite de la saison en cours, chaque match pesant `2^(-ancienneté / halfLife)` ([mercato, 3.1](mercato.md)).
2. Absences : raison MPG du match (blessé, suspendu) et, avec `statusHistory` (défaut : activé), toute journée où la liste MPG publiée avant la journée le donnait blessé ou suspendu et où il n'a pas joué ([données, 4.4](donnees.md)). Ces journées tiennent leur place dans la fenêtre mais ne comptent pas dans le taux : un titulaire blessé la moitié de la saison n'est pas vu comme un remplaçant.
3. Taux : somme des poids des matchs avec une note / somme des poids des matchs où il était disponible ; sans rien `unknownPlayProbability`.
4. Forme : `P = (1 − recentPlayWeight) · taux + recentPlayWeight · (joués / matchs sur les recentMatches derniers matchs)`.
5. Plafond `maxPlayProbability`.
6. Statut MPG : × 0 si blessé, suspendu ou absent ; × `uncertainFactor` si incertain. Dans les matchs simulés du mercato, un suspendu ne manque que la première journée (`suspensionsServed`).
7. 0 si son club ne joue pas cette journée (si aucune affiche n'est connue, tous les clubs sont supposés jouer).
8. Diagnostic post mortem « oracle » : probabilité imposée (`forcedPlayProbability`).

**Note attendue.**

1. Moyenne des notes de la fenêtre glissante, avec les mêmes poids ; échantillon = somme des poids des matchs notés.
2. **Chance du club retirée** (`luckRemovalX` par poste) : pour chaque match noté du détail, effet du score de son club au-delà de son niveau habituel :
   `chance = concededX · (encaissés habituels − encaissés ce jour) + scoredX · (marqués ce jour − marqués habituels)` ;
   chaque match de la saison en cours corrige sa propre note, avec son poids (un gardien dont la défense a peu encaissé a une moyenne gonflée par des buts évités qui ne se répètent pas). Les scores N-1 ne sont pas chargés : pas de correction.
3. **Lissage** vers l'a priori du poste : `note = (somme + k · a_priori) / (échantillon + k)`, `k = ratingShrinkMatches` ; a priori = note moyenne du poste dans le championnat (si `linePrior` et au moins 20 matchs notés au poste), sinon `defaultRating`.
4. **Peu de titularisations** : × `lowStartFactor + (1 − lowStartFactor) · min(1, titularisations / fullStartMatches)` (sans effet avec le défaut 1).
5. **Forme** : `note = (1 − recentRatingWeight) · note + recentRatingWeight · moyenne des derniers matchs notés` (chance retirée aussi). C'est la `baseRating` (hors contexte du match).
6. **Contexte du match** : `ajustement = concededX · (encaissés habituels − encaissés attendus) + scoredX · (marqués attendus − marqués habituels)` ; `meanRating = clamp(baseRating + ajustement, 2, 9)`.

**Dispersion.** `σ² = (deviationPriorMatches · defaultDeviation² + Σ(note − moyenne)²) / (deviationPriorMatches + n − 1)` sur les notes de la saison (n ≥ 2), sinon `defaultDeviation`. Part individuelle : `residualDeviation = σ · residualFactor` (le reste vient du score du match simulé).

**Buts attendus (s'il joue).** `(buts + k · goalPriorX) / (échantillon + k)`, `k = goalShrinkMatches`, mêmes matchs et mêmes poids que la note ; × `clamp(buts attendus du club / buts habituels du club, 0,4, 2,5)` ; 0 pour un gardien.

**Valeur heuristique.** `Score = P · meanRating + (1 − P) · replacementRating` (0 si P = 0) : sert au choix initial des titulaires, du banc, du capitaine et des alternatives.

**Marge sur le gardien adverse** : `opponentKeeperMargin` est ajouté à la note (de base et attendue) du gardien adverse (test de robustesse : buts MPG plus difficiles).

### 3.4 Simulation (nombres aléatoires communs)

Les compositions utilisent des scénarios communs dans chaque lot. La sélection des finalistes et leur audit utilisent des lots indépendants. Voir [Simulation et décision](decision.md) pour les paramètres et les limites.

Pour chaque scénario :

1. score de chaque match réel : `Poisson(λ_dom)`, `Poisson(λ_ext)` — commun à tous les joueurs des deux clubs (corrélation des notes d'un même club) ;
2. tirer la participation, puis attribuer chaque but du club à un seul joueur présent ou à la catégorie résiduelle. Une affiche inconnue conserve le tirage individuel. Le bruit de note suit une normale centrée réduite `z`.
   - `note = clamp(arrondi au 0,5 de [baseRating + effet du score du club − intensitéEffective · ratingPerGoal + z · residualDeviation + buts · ratingPerGoal], 1, 10)`, avec `effet du score = concededX · (encaissés habituels − encaissés du scénario) + scoredX · (marqués du scénario − marqués habituels)` ; un gardien ne marque pas. L’intensité effective tient compte de la renormalisation des parts de buts décrite dans [Simulation et décision](decision.md).

Évaluation d'une compo : pour chaque scénario, les joueurs sans note sont `DidNotPlay` (le moteur fait les remplacements), le moteur joue le match, on cumule les points (3/1/0 ; **un nul vaut 1,5 en élimination directe**, une chance sur deux de se qualifier), V/N/D, buts réels et MPG pour et contre, et la « note de match » `(buts pour − buts contre) + clamp((moyenne − moyenne adverse) / 4, −0,45, 0,45)`.

### 3.5 Recherche de la compo

0. **Compo probable de l'adversaire** (feuille de référence avant tirage des stratégies) : formation de sa journée précédente (sauf 4-2-4), sinon la formation standard de meilleure valeur heuristique (somme des Score des titulaires, −2,5 par case vide) ; titulaires, banc, capitaine et remplacements tactiques construits comme pour nous, sans bonus. Effectif inconnu : Rotaldos. Diagnostic « oracle adverse » : sa vraie compo d'origine (bonus compris) si tous ses titulaires sont connus.
1. **Chaque formation standard** : titulaires = meilleurs Score de chaque ligne ; feuille construite :
   - banc de 7 : meilleur gardien restant, le meilleur restant de chaque ligne de champ, puis les meilleurs Score restants (hors gardiens), trié par poste puis Score ;
   - capitaine : meilleur Score de champ titulaire (si le capitaine est disponible dans la ligue) ;
   - **remplacements tactiques** : par ligne de champ, le i-ème meilleur remplaçant (note attendue, P(jouer) ≥ `minSubPlayProbability`) sur le i-ème titulaire le plus faible ; seuil = note attendue du remplaçant − `subMargin` − bonus perdus par le titulaire (capitaine, défense), arrondi au 0,5 supérieur, borné à [3 ; 7], ignoré sous 4 ; gain estimé `P_tit · P_rempl · max(0, Σ P(note) · (note_rempl − bonus perdus − note))`, somme sur les notes au demi-point strictement sous le seuil (loi normale arrondie) ; on garde les `maxTacticalSubs` plus rentables.
   Chaque feuille est évaluée par simulation ; les formations sont classées.
2. **Affinage** des sept formations standard (1 en mode `quick` ; aucun en `bonusGainsOnly`) et de la **compo enregistrée sur MPG** (sans son bonus, si sa formation est standard) :
   - jusqu'à `searchPasses` passes d'**échanges titulaire / remplaçant** : pour chaque case de titulaire, chaque alternative de la ligne (les `alternativesPerSlot` meilleurs Score et les `alternativesPerSlot` meilleures notes parmi les joueurs à P ≥ 0,3 ; 0 = tous) ; la feuille est reconstruite (banc, capitaine, remplacements tactiques) et évaluée ; l'échange est retenu s'il rapporte plus de `searchMinGain` points attendus, plus `demotionMinGain` s'il met sur le banc un joueur de meilleur Score ; arrêt dès qu'une passe n'améliore rien ;
   - **capitaine** : chaque titulaire de champ est testé en simulation, avec les remplacements tactiques tels quels puis recalculés pour ce capitaine (le +0,5 ne sert qu'aux buts MPG — perdu si le joueur marque en réel — ou à la moyenne de sa ligne : le plus fort n'est pas forcément le meilleur choix).
   La meilleure feuille affinée sert de référence pour le calcul des bonus avant la sélection finale.
3. **Impact de chaque joueur** (explications) : titulaire → points perdus en le remplaçant par la meilleure alternative de sa ligne (Rotaldo s'il n'y en a pas) ; non titulaire → meilleur écart en le mettant à la place d'un titulaire de sa ligne.
4. **Bonus** : chaque bonus en stock est essayé sur chaque formation affinée (4-2-4 : meilleure compo 4-2-4 construite) ; gain = points attendus avec le bonus − points attendus sans bonus.
   - McDo+ : meilleur Score de champ titulaire hors capitaine ;
   - Valise : titulaire adverse maximisant `P · (buts attendus + 0,1 · max(0, note − 5) pour milieux et attaquants)` ;
   - Miroir dépend des bonus tirés pour l’adversaire.
5. **Jouer le bonus maintenant ou le garder ?** Pour chacun des `RemainingGameweeks() − 1` matchs suivants de la ligue (vrais adversaires, vraies affiches) : optimisation rapide (`bonusGainsOnly`, `bonusFutureSimulations` scénarios), gains × `bonusFutureFactor` ; journées sans affiche connue (playoffs) : gain moyen des matchs connus.
   Valeur du stock par programmation dynamique : `V(t, stock) = max(V(t+1, stock), max_i [gain_t(i) + V(t+1, stock − i)])`, un bonus par match, jamais un gain < `bonusMinGain`.
   **Bonus gardés pour les playoffs** (ligues avec playoffs, `playoffBonuses`) : choisis sur les chances de titre, pas sur les points. `WMPGLineupOptimizer::PlanPlayoffBonuses` calcule les compos de tous les coachs (comme l'analyse de ligue), puis simule `playoffBonusDraws` saisons pour chaque combinaison de nos bonus prévus en saison régulière qu'on garderait (un par tour de playoffs au plus). Valeur = moyenne des chances de titre dans deux cas : rivaux jouant leurs bonus comme prévu, et chaque rival gardant aussi ses deux derniers. Un bonus de plus n'est gardé que s'il rapporte au moins `playoffBonusMinGain`. S'y ajoutent les bonus qu'aucune journée régulière ne mérite. Le 4-2-4 n'est jamais gardé. Les bonus gardés ne sont jamais recommandés en saison régulière ; pour les autres, `RemainingGameweeks()` s'arrête à la fin de la saison régulière. Limites : playoffs simulés avec des compos heuristiques et les bonus joués du plus fort au plus faible (gain moyen mesuré), rivaux non optimisés.
   Coût d'opportunité d'un bonus = `V(0, stock) − V(0, stock − 1 exemplaire)`. Un bonus est **recommandé** si son gain ≥ `bonusMinGain` et dépasse son coût d'opportunité ; s'il y en a plusieurs, celui dont l'écart est le plus grand.
6. **Compo enregistrée** : évaluée telle quelle (avec son bonus) et sans son bonus, pour comparaison.

7. **Remplacements live** (`gameSettings.liveSubstitutesAvailable`, pas en mode rapide) : pour la compo recommandée et chaque formation affinée, mêmes titulaires, capitaine et bonus, sans remplacements tactiques (MPG impose de choisir l'un ou l'autre à chaque match).
   - Paires possibles : un titulaire de champ et un joueur de **tout l'effectif** (même poste, ou poste inférieur avec -1 par poste), P(jouer) ≥ `minSubPlayProbability`, dont le match ne commence pas avant celui du titulaire. Si le match du titulaire a commencé au moins 2 h plus tôt, sa note est connue : seuil calculé comme pour un remplacement tactique, et un buteur ne sort jamais. Sinon, il n'est remplacé que s'il est absent.
   - Choix par gain estimé décroissant : un premier remplaçant par titulaire, chacun une fois, puis un second choix qui ne joue pas avant le premier (il peut être partagé). Les consignes utilisées dans moins de 2 % des simulations sont retirées.
   - **Titulaires pour le live** (`liveLineups`, une compo par formation) : recherche locale évaluée en mode live, avec le bonus recommandé, pour chaque formation depuis sa feuille affinée (et la recommandée pour la sienne ; avec le bonus 4-2-4, cette formation seule) : échanges avec chaque joueur de la même ligne à P(jouer) ≥ 0,3 (gain > `searchMinGain`, `searchPasses` passes au plus), puis capitaine. Chaque compo trouvée est comparée à la recommandée en tactique sur un lot indépendant deux fois plus grand (écart apparié et marge à 95 %) ; toutes les valeurs live affichées viennent de ce lot.
   - Évaluation sur les mêmes scénarios que le mode tactique. Le gardien est remplacé d'office par le second s'il ne joue pas (règles officielles) ; un autre absent non remplacé est un Rotaldo.
   - Hypothèses favorables au live : le coach est présent à chaque coup d'envoi et les compos officielles sont connues (en réalité, un joueur sur le banc peut entrer en jeu, ou non).

Diagnostic `explainFormations` : pour chaque formation affinée, points attendus et détail des buts normalement, sans bonus de défense et sans remplacements tactiques.

### 3.6 Paramètres de l'optimiseur

Défauts calibrés par backtest (`--modeltest`, championnat 4, 2026) et par post mortem ; ils ne doivent pas être changés sans nouveau backtest. Identifiants exacts (onglet des réglages et `set=` de `--modeltest`) ; X = G, D, M ou A (gardien, défenseur, milieu, attaquant).

**Simulation**

| Identifiant   | Défaut | Plage     | Signification et effet                                                                                        |
| ------------- | ------ | --------- | ------------------------------------------------------------------------------------------------------------- |
| `simulations` | 2000   | 200–20000 | Scénarios joués pour chaque compo. Plus il y en a, plus les écarts sont fiables (et plus le calcul est long). |
| `seed`        | 1      | 1–100000  | Graine aléatoire : change les scénarios tirés (résultats reproductibles à graine égale).                      |

**Temps de jeu**

| Identifiant              | Défaut | Plage | Signification et effet                                                                                                                                   |
| ------------------------ | ------ | ----- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `recentMatches`          | 3      | 0–10  | Derniers matchs pris en compte pour la forme (note) et le temps de jeu récent.                                                                           |
| `historyWindow`          | 30     | 1–76  | Fenêtre glissante : dernières journées prises en compte (temps de jeu, note, buts), jouées ou non, saison précédente à la suite. |
| `halfLife`               | 20     | 0–200 | Demi-vie en journées (0 : pas de décroissance). Mesure du 2026-12-27 (`--modeltest`, championnats 1 à 5, J2-J5 / J4-J10 / J11-J17), ancien modèle -> fenêtre 30, demi-vie 20 : erreur sur la note 0,921 / 0,952 / 0,961 -> 0,920 / 0,953 / 0,961 ; Brier de présence 0,140 / 0,135 / 0,121 -> 0,141 / 0,136 / 0,121 : équivalent. |
| `statusHistory`          | activé | case  | Retire du taux de jeu (N et N-1) les journées où MPG donnait le joueur blessé ou suspendu et où il n'a pas joué. Backtest du 2026-12-20 (activé / désactivé), Brier de présence : Ligue 1 J4-J14 0,1056 / 0,1063 ; Premier League J4-J16 0,1101 / 0,1108. |
| `recentPlayWeight`       | 0,4    | 0–1   | Part des derniers matchs dans la probabilité d'avoir une note.                                                                                           |
| `uncertainFactor`        | 0,6    | 0–1   | Facteur de la probabilité de jouer d'un joueur au statut incertain.                                                                                      |
| `unknownPlayProbability` | 0,3    | 0–1   | Probabilité de jouer sans aucune donnée de temps de jeu.                                                                                                 |
| `maxPlayProbability`     | 1,0    | 0,5–1 | Plafond de la probabilité de jouer (le backtest suggère ~0,9, mais le post mortem donne le meilleur résultat à 1).                                       |

**Notes**

| Identifiant                                | Défaut              | Plage             | Signification et effet                                                                                 |
| ------------------------------------------ | ------------------- | ----------------- | ------------------------------------------------------------------------------------------------------ |
| `defaultRating`                            | 5,0                 | 2–8               | Note attendue sans historique ; a priori du lissage si `linePrior` est faux ou le poste peu renseigné. |
| `ratingShrinkMatches`                      | 6                   | 0–20              | Lissage de la note : comme si le joueur avait joué ce nombre de matchs à l'a priori.                   |
| `goalShrinkMatches`                        | 8                   | 0–30              | Lissage des buts : comme si le joueur avait joué ce nombre de matchs au rythme typique du poste.       |
| `goalPriorD` / `goalPriorM` / `goalPriorA` | 0,035 / 0,10 / 0,18 | 0–0,5 (A : 0–0,8) | Buts par match joué typiques du poste (cible du lissage).                                              |
| `recentRatingWeight`                       | 0,15                | 0–1               | Part de la forme (moyenne des derniers matchs) dans la note attendue.                                  |
| `defaultDeviation`                         | 1,0                 | 0,3–2,5           | Écart-type des notes par défaut.                                                                       |
| `deviationPriorMatches`                    | 10                  | 0–40              | Lissage de l'écart-type vers la valeur par défaut.                                                     |
| `lowStartFactor`                           | 1,0                 | 0,5–1             | Part de la note d'un joueur sans titularisation (1 = aucun malus, le mieux calibré).                   |
| `fullStartMatches`                         | 5                   | 1–20              | Titularisations pour une note pleine (malus linéaire en dessous).                                      |
| `opponentKeeperMargin`                     | 0,5                 | −1–2              | Points ajoutés à la note attendue du gardien adverse (robustesse : buts MPG plus difficiles).          |
| `residualFactor`                           | 0,8                 | 0,3–1             | Part individuelle de l'écart-type ; le reste vient du score du match, tiré une fois par club.          |
| `ratingPerGoal`                            | 1,25                | 0–2               | Hausse de note quand le joueur marque.                                                                 |
| `homeGoalFactor` / `awayGoalFactor`        | 1,05 / 0,95         | 0,5–1,5           | Multiplicateurs des buts attendus à domicile / à l'extérieur.                                          |

**Effet du score du match**

| Identifiant                                                       | Défaut                    | Plage | Signification et effet                                                                                                                  |
| ----------------------------------------------------------------- | ------------------------- | ----- | --------------------------------------------------------------------------------------------------------------------------------------- |
| `clubShrinkMatches`                                               | 30                        | 0–60  | Sans ClubElo : lissage des buts par match des clubs vers la moyenne (la forme d'un club sur quelques journées ne prédit presque rien).  |
| `eloScale`                                                        | 0,16                      | 0–0,6 | ClubElo : 100 points d'écart multiplient les buts marqués par exp(valeur) et les encaissés par exp(−valeur). 0 = sans ClubElo.          |
| `eloShrinkMatches`                                                | 50                        | 0–200 | ClubElo : poids (en matchs) de l'a priori Elo face aux buts réels de la saison.                                                         |
| `concededG` / `concededD` / `concededM` / `concededA`             | 0,75 / 0,52 / 0,26 / 0,16 | 0–1,5 | Note perdue par un joueur du poste pour chaque but encaissé par son club.                                                               |
| `scoredG` / `scoredD` / `scoredM` / `scoredA`                     | 0,15 / 0,25 / 0,25 / 0,22 | 0–1,5 | Note gagnée pour chaque but marqué par son club (hors ses propres buts).                                                                |
| `luckRemovalG` / `luckRemovalD` / `luckRemovalM` / `luckRemovalA` | 1 / 1 / 1 / 1             | 0–1   | Part retirée de la note moyenne passée de l'effet du score de son club au-delà de son niveau (0 = note brute, 1 = correction complète). |
| `linePrior`                                                       | vrai                      | —     | Lissage vers la note moyenne du poste dans le championnat plutôt que vers `defaultRating`.                                              |

**Composition**

| Identifiant             | Défaut | Plage | Signification et effet                                                                                                                                      |
| ----------------------- | ------ | ----- | ----------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `replacementRating`     | 4,5    | 0–6   | Note retenue dans le Score quand un joueur ne joue pas (remplacé par le banc) : plus elle est haute, plus on ose aligner des joueurs forts mais incertains. |
| `subMargin`             | 0      | −1–2  | Seuil du remplacement tactique = note attendue du remplaçant − cette marge (− bonus perdus), arrondi au 0,5 supérieur.                                      |
| `maxTacticalSubs`       | 5      | 0–6   | Remplacements tactiques proposés au plus (le moteur n'en applique jamais plus de 5).                                                                        |
| `minSubPlayProbability` | 0,5    | 0–1   | Probabilité de jouer minimum d'un remplaçant tactique.                                                                                                      |
| `searchPasses`          | 3      | 0–6   | Passes d'échanges titulaire / remplaçant testés par simulation.                                                                                             |
| `alternativesPerSlot`   | 0      | 0–10  | Joueurs testés à chaque poste (meilleurs Score et meilleures notes) ; 0 = tous.                                                                             |
| `searchMinGain`         | 0,01   | 0–0,2 | Gain minimum (points attendus) pour retenir un échange (en dessous : bruit).                                                                                |
| `demotionMinGain`       | 0,03   | 0–0,3 | Supplément exigé quand l'échange met sur le banc un joueur de meilleur Score.                                                                               |

**Bonus**

| Identifiant              | Défaut | Plage    | Signification et effet                                                     |
| ------------------------ | ------ | -------- | -------------------------------------------------------------------------- |
| `bonusMinGain`           | 0,1    | 0–1      | Gain minimum pour jouer un bonus (maintenant comme plus tard).             |
| `bonusFutureSimulations` | 500    | 100–5000 | Scénarios par match futur pour estimer le gain d'un bonus gardé.           |
| `bonusFutureFactor`      | 0,85   | 0,3–1    | Décote des gains futurs (compos, blessures et formes futures incertaines). |
| `playoffBonuses`         | activé |          | Garder des bonus pour les playoffs selon les chances de titre. Désactivé : playoffs comptés comme des journées ordinaires. |
| `playoffBonusMinGain`    | 0,01   | 0–0,1    | Probabilité de titre minimale rapportée par chaque bonus gardé en plus.    |
| `playoffBonusDraws`      | 5000   | 500–20000 | Saisons simulées par combinaison de bonus gardés.                         |

Constantes non paramétrables : P(jouer) ≥ 0,3 pour figurer parmi les « meilleures notes » de la recherche ; seuil tactique borné à [3 ; 7] et ignoré sous 4 ; écart-type minimum 0,3 pour le gain d'un remplacement tactique ; note attendue bornée à [2 ; 9], note simulée à [1 ; 10] ; buts du joueur × [0,4 ; 2,5] selon l'adversaire ; nul en tournoi = 1,5 point ; 7 formations affinées (1 en mode rapide).

---

## 4. Outils en ligne de commande

### 4.1 `--matchtest` (validation du moteur)

```
WaterMPG.exe --matchtest [fichier de sortie] [dossier]
```

- `fichier de sortie` : défaut `WaterMPG_matchtest.txt` ;
- `dossier` : défaut dossier courant ; tous les `*.json` y sont lus :
  - `/division/{id}` (type `mpg_division`) : règle d'égalité (`gameSettings.isOneWay` → l'attaquant ; sinon le domicile) ;
  - `/division/{id}/game-week/{n}/matches` (contient `divisionMatches`) : matchs terminés, compo finale officielle et résultats du serveur ;
  - `/match-team-formations/division-match/{id}/previous-formations-by-teams` : compos d'origine (avant remplacements), clé `équipe#journée` tirée de l'id `..._<journée>_<match>_<équipe>`.

Rapport :

- **A. Depuis la compo finale officielle** : scores exacts, bonus par joueur (bonus + malus de poste comparés à `bonusRating`), buts MPG par joueur ;
- **B. Depuis la compo d'origine** : compo finale retrouvée case par case (remplacements) et scores exacts ;
- valeur d'un point de note pour un titulaire par poste (+1 / −1 sur les matchs réels rejoués, de 4,5 à 5,5, but réel en plus) ;
- égalités décisives contraires à la règle ;
- détail de chaque match en écart (`[A]`, `[B]`) avec les événements du moteur.

### 4.2 `--modeltest` (backtest des prévisions)

```
WaterMPG.exe --modeltest [sortie] [championnat] [mpg_division_... ...] [depuis=N] [jusqu=N] [periode=A-B ...] [set=nom;id=valeur;id=valeur ...] [detail] [evaluateur] [horizon=N]
```

(Analyse des arguments dans `WMPGSelfTest.cpp` ; calcul dans `WMPGRunModelBacktest`.)

| Argument                   | Défaut                   | Effet                                                                                                                                                        |
| -------------------------- | ------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `sortie`                   | `WaterMPG_modeltest.txt` | Fichier du rapport.                                                                                                                                          |
| `championnat`              | 4                        | Identifiant du championnat MPG (données chargées avec le détail match par match et l'historique ClubElo ; token `token.txt` et cache du dossier de données). |
| `mpg_division_...`         | —                        | Divisions MPG dont les compos d'origine des matchs terminés servent à la partie 3 (« joueurs alignés »).                                                     |
| `depuis=N` / `jusqu=N`     | 4 / 0                    | Période de journées réelles (0 = jusqu'à la dernière jouée), si aucun `periode=`.                                                                            |
| `periode=A-B`              | —                        | Période (plusieurs possibles).                                                                                                                               |
| `set=nom;id=valeur;...`    | `defauts`                | Jeu de paramètres de l'optimiseur remplacés (plusieurs possibles) ; avec plusieurs jeux, une ligne de résumé par période et par jeu.                         |
| `detail`                   | —                        | Rapport complet de chaque jeu même s'il y en a plusieurs.                                                                                                    |
| `evaluateur` / `horizon=N` | — / 5                    | Backtest de l'évaluateur du mercato au lieu de l'optimiseur de compo.                                                                                        |

Principe : pour chaque journée réelle G de la période, la saison est **tronquée** (`WMPGTruncateSeason` : résultats, détail et totaux des joueurs antérieurs à G, bilans des clubs, ClubElo à la date ; statuts MPG remis à « disponible ») et les prévisions sont faites avec ces seules données, puis comparées au réel. Les joueurs transférés en cours de saison (adversaire différent) sont ignorés.

Rapport :

1. **Matchs réels** : buts prévus / réels à domicile et à l'extérieur, rapport domicile/extérieur, erreur quadratique (modèle et moyenne constante), calibration par quart de buts prévus, lignes `MATCH;journée;date;domicile;extérieur;prévu dom;prévu ext;buts dom;buts ext` ;
2. **Tous les joueurs** : calibration de la probabilité d'avoir une note (disponibles, puis tous), note prévue / réelle par poste (biais, RMSE, RMSE naïf, z), par tranche de note prévue, domicile / extérieur, buts par poste et par tranche ; sensibilités mesurées par moindres carrés (`note − note de base = c + s_enc · (encaissés habituels − encaissés) + s_marq · (marqués − marqués habituels) + s_but · (buts − attendus)`) comparées aux paramètres ;
3. **Joueurs alignés dans les ligues MPG** (compos d'origine) : mêmes mesures, puis par équipe et par match ;
4. **Résumé** sur une ligne : EQM des matchs (et constante), pente ; notes (biais, EQ, pente), buts (réel / prévu, ≥ 0,3, déviance de Poisson) pour tous et pour les joueurs alignés ; pente et EQ par poste.

### 4.3 `--clubtest` (coût d'une paire de titulaires du même club)

```
WaterMPG.exe --clubtest [fichier] [scénarios]
```

Défauts : `WaterMPG_clubtest.txt`, 100000 scénarios. Deux équipes types en 3-4-3, chaque joueur dans un club différent ; on place deux (ou trois) de nos titulaires dans le même club (même match réel), sans changer leur niveau, et on compare les points attendus (tirages communs : seule la corrélation change), pour trois écarts de force (−0,4, 0, +0,4). Mesure utilisée par l'optimiseur d'effectif (mercato).
