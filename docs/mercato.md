# WaterMPG — Pipeline mercato : documentation fonctionnelle

Ce document décrit le fonctionnement de l'aide au mercato de WaterMPG : d'où viennent les données, comment chaque joueur est évalué, comment ses prix et mises sont estimés et comment l'effectif optimal est construit. Il donne pour chaque module les formules utilisées et la liste complète de ses paramètres (identifiant exact tel qu'il apparaît dans `settings.json`, valeur par défaut, plage, signification, effet).

Les valeurs par défaut ont été calibrées par backtest (`--modeltest`, `--matchtest`, `--clubtest`) : il est conseillé de ne les modifier qu'en connaissance de cause. Le bouton « Réinitialiser » des réglages les restaure.

---

## 1. Vue d'ensemble

```
 Source (API MPG, MPGStats, ClubElo)
        |
        v
 WMPGMercatoDataSet  (joueurs, clubs, matchs, règles de la ligue, état du mercato)
        |
        |  1. disponibilité (possédé / acheté par un autre coach)
        v
 Évaluateur  ------------>  une WMPGPlayerEvaluation par joueur
        |                    (note, P(jouer), buts attendus, note attendue, notes par journée...)
        v
 Modèle de prix  -------->  une WMPGBidRange par joueur
        |                    (mise min = cote, mise conseillée, mise max, valeur juste, prix de marché)
        |                    Tournoi : prix fixes de l'organisateur (pas de modèle de prix)
        v
 Optimiseur d'effectif -->  WMPGSquadPlan
                             (effectif retenu, mise par cible, classement des formations candidates)
```

Le moteur (`WMPGMercatoEngine`) orchestre ces étapes. Chaque étape est un **module interchangeable** choisi dans l'onglet Réglages :

| Étape                                                        | Modules disponibles (identifiant)                                                     | Par défaut             |
| ------------------------------------------------------------ | ------------------------------------------------------------------------------------- | ---------------------- |
| Évaluation                                                   | `matchpoints` (Points de match attendus), `weighted` (Critères pondérés)              | `matchpoints`          |
| Prix                                                         | `valueOverReplacement` (Valeur au-dessus du remplaçant)                               | `valueOverReplacement` |
| Optimisation de l'effectif                                   | `simulated` (Formations simulées), `knapsack` (Sac à dos par poste + diversification) | `simulated`            |
| Optimiseur de compo (journée, utilisé aussi par `simulated`) | Monte Carlo                                                                           | —                      |

### 1.1 Exécution

- À chaque changement de données ou de réglage (si le recalcul automatique est actif), l'évaluation et les prix sont recalculés immédiatement ; l'optimisation de l'effectif (longue avec `simulated`) ne se lance qu'au clic sur **Optimiser** (jamais au chargement ni après une modification), en arrière-plan sur une copie des données.
- Si les données ou les réglages changent pendant ce calcul, il n'est pas interrompu : son résultat est jeté et le calcul est relancé avec les nouvelles entrées. Si le jeu de données a été rechargé entre-temps, le résultat de l'ancien jeu n'est jamais appliqué.
- Hors phase de mercato (ligue lancée, tournoi rejoint), seuls évaluation et prix sont recalculés ; l'optimisation ne se lance qu'à la demande.

### 1.2 Garde-fou : la cote est la mise minimale

Quels que soient le modèle de prix et l'optimiseur, aucune fourchette ni mise prévue ne descend sous la cote MPG du joueur (minimum 1). Si un module proposait une mise plus basse, elle est relevée à la cote et le plan affiche « ANOMALIE » (et « Budget dépassé » si la correction fait sortir du budget).

### 1.3 Persistance des réglages

Les paramètres de tous les modules (même non sélectionnés) et le module choisi pour chaque étape sont sauvegardés dans `settings.json` sous la forme `modules.<étape>.<module>.<paramètre>`. Un paramètre absent du fichier garde sa valeur par défaut ; un paramètre inconnu est ignoré (`data.previousSeasonWeight` et `previousSeasonMatches`, remplacés par la fenêtre glissante, restent sans effet dans un ancien fichier) ; une valeur hors plage est ramenée dans la plage (et arrondie pour les entiers / booléens).

Migrations à l'ouverture d'un ancien fichier (`version`) :
- version < 2 : l'évaluateur sélectionné est ignoré (on garde `matchpoints`) ;
- version < 3 : l'optimiseur sélectionné est ignoré (on garde `simulated`) ;
- version < 4 : les paramètres recalibrés par backtest reprennent leur nouvelle valeur par défaut (optimiseur de compo : `ratingShrinkMatches`, `goalPrior*`, `recentRatingWeight`, `lowStartFactor`, `ratingPerGoal`, `homeGoalFactor`, `awayGoalFactor`, `clubShrinkMatches`, `conceded*`, `scored*` ; évaluateur `matchpoints` : `club.shrinkMatches`, `data.ratingShrinkMatches`, `data.goalShrinkMatches`, `data.subAppearanceWeight`, `data.recentStartWeight`, `points.conceded.*`, `points.ratingPerGoal`).

---

## 2. Données d'entrée

Le jeu de données (`WMPGMercatoDataSet`) est neutre vis-à-vis de la source :

- **Ligue** : nombre de coachs, budget (500 par défaut), effectif minimal par poste (2 G, 6 D, 6 M, 4 A), effectif maximal (30, ou la limite de l'option de ligue « Limiter les effectifs » : `gameSettings.squadRestrictions`, total ou par poste ; offres du tour comprises), journées réelles couvertes par la compétition MPG (`firstGameweek` → `lastGameweek`), calendrier MPG domicile / extérieur s'il est publié, ligue aller simple.
- **État du mercato** : tour (1, 2, 3...), budget restant, joueurs déjà possédés (avec prix payé), joueurs déjà achetés par d'autres coachs.
- **Joueurs** : poste MPG (G, D, M, A) et poste fin (DC, DL, MD, MO...), cote, club, statut MPG (disponible, incertain, blessé, suspendu, absent), statistiques saison N et N-1 (matchs du club, matchs joués, titularisations, minutes, note moyenne, buts dont penaltys, passes, clean sheets) et détail match par match (saison N : souvent les derniers matchs seulement, parfois toute la saison ; saison N-1 : complet), éventuellement les enchères observées sur MPGStats.
- **Clubs** : bilan domicile / extérieur saisons N et N-1, historique Elo (ClubElo).
- **Matchs réels** : journée, équipes, score si joué.
- **Tournoi** (le cas échéant) : prix fixes des joueurs éligibles, limite de joueurs par club, 18 joueurs au plus.

### 2.1 Enchères observées (MPGStats)

Pour chaque joueur connu de MPGStats et chaque taille de ligue (toutes tailles, 6, 8, 10 coachs) : nombre de ventes, part des ligues où il est acheté au tour 1, 2, 3, et distribution du prix payé au premier tour (quantiles).

- **Échantillon utilisé** : la taille de ligue la plus proche (6, 8 ou 10) si elle a au moins 8 ventes, sinon l'échantillon toutes tailles, sinon la taille la plus proche même avec peu de ventes.
- **Prix récents** : pendant le mercato, les 60 joueurs libres les plus disputés utilisent la période courte de MPGStats (voir [Données](donnees.md)). Sur 319 offres réelles de décembre 2026, l'erreur (Brier) passe de 0,223 à 0,190 et les chances restent surestimées d'environ 7 points.
- **Prix médian** : quantile 0,5 de la distribution des prix (interpolation linéaire).
- **Probabilité de remporter le joueur avec une mise b au tour t** :
  - le taux d’achat conditionnel tient compte des départs aux tours précédents. Une part libre nulle entraîne un taux nul par convention.
  - la distribution du prix maximal est corrigée pour N−1 adversaires parmi N coachs, avec priorité uniforme entre ex æquo. Voir [Optimisation conjointe des enchères](encheres.md) pour le calcul complet.


---

## 3. Évaluation des joueurs

Les deux évaluateurs partagent le même **contexte d'évaluation** (`WMPGEvaluationContext`), qui calcule la force des clubs, le calendrier et les métriques de chaque joueur. Ils diffèrent dans la façon de transformer ces métriques en note.

### 3.1 Outils statistiques

- **Fenêtre glissante** (`WMPGMatchHistory`) : les matchs du joueur des deux dernières saisons sont mis bout à bout (la J38 de N-1 précède la J1 de N) et chacun est pondéré par son ancienneté : `poids = 2^(-i / h)` si `i < fenêtre`, 0 sinon, avec i = nombre de journées écoulées depuis (0 : dernière journée jouée), h = `data.halfLife` et fenêtre = `data.historyWindow`. L'ancienneté compte toutes les journées, que le joueur ait joué ou non. En début de saison, N-1 pèse donc presque tout ; il s'efface ensuite tout seul (à la J17, il reste les 13 dernières journées de N-1). Titularisation, note, buts et passes sont des moyennes ainsi pondérées, et la taille d'échantillon est la somme des poids (au plus environ 19 matchs avec les défauts).
  - Détail d'une saison indisponible ou partiel : le reste de ses totaux est réparti sur les journées inconnues, au poids moyen de ces journées.
  - Mesure du 2026-12-27 (`--modeltest … evaluateur`, moyenne des championnats 1 à 5, corrélation points prévus / réels sur 5 journées, périodes J2-J5 / J4-J10 / J11-J16) : ancien modèle (totaux N-1 au poids 0,35) 0,468 / 0,490 / 0,527 ; ancien modèle au poids 0,095 : 0,458 / 0,481 / 0,524 ; fenêtre 30 et demi-vie 20 : 0,463 / 0,487 / 0,522 ; fenêtre 38 et demi-vie 20 : 0,466 / 0,489 / 0,523 ; fenêtre 20 et demi-vie 10 : 0,454 / 0,483 / 0,523. Écarts faibles : la fenêtre ne prédit pas mieux que l'ancien réglage, elle évite d'avoir à le changer en cours de saison. Oublier plus vite (demi-vie 10) ne gagne rien.
- **Mélange N / N-1 (Blend)**, pour les bilans de clubs seulement : `(v_N × n_N + v_N-1 × n_N-1 × w) / (n_N + n_N-1 × w)`, où n est la taille d'échantillon (matchs) de chaque saison et w le poids d'un match de la saison précédente. 0 si aucun échantillon.
- **Lissage bayésien (Shrink)** : `(v × n + a priori × k) / (n + k)` : on ajoute k matchs « fictifs » à la valeur a priori (moyenne du poste ou club moyen). Un petit échantillon est tiré vers l'a priori, un gros échantillon garde sa valeur.

### 3.2 Force des clubs

**Avec ClubElo** (si `club.eloScale` > 0 et au moins la moitié des clubs du championnat ont un Elo) :
1. A priori : `d = (Elo - Elo moyen) / 100`, attaque = `exp(eloScale × d)`, faiblesse défensive = `exp(-eloScale × d)`, renormalisés pour une moyenne de 1 sur le championnat (un club sans Elo est moyen).
2. Sur les matchs joués de la saison : buts réels (divisés par la moyenne de buts par équipe et par match) et buts attendus d'après l'a priori (`attaque × faiblesse adverse × √avantage domicile` à domicile, `/ √avantage domicile` à l'extérieur).
3. Correction : `attaque = a priori × (buts réels + k × a priori) / (buts attendus + k × a priori)` avec k = `club.eloShrinkMatches` ; même formule pour la faiblesse défensive. L'a priori Elo « vaut » k matchs.

**Sans ClubElo** : attaque = buts marqués par match / moyenne du championnat (idem pour les buts encaissés), saisons N et N-1 mélangées avec le poids `club.previousSeasonWeight`, puis lissées vers 1 avec `club.shrinkMatches` matchs fictifs. Le bilan N-1 est reconstruit depuis le pool de joueurs : peu fiable.

### 3.3 Calendrier

Sur la période de la compétition MPG, pour chaque match du club (h = √avantage domicile) :
- facteur offensif = faiblesse défensive de l'adversaire × h à domicile, / h à l'extérieur (> 1 : adversaire qui encaisse beaucoup) ;
- facteur défensif = h / attaque adverse à domicile, 1 / (h × attaque adverse) à l'extérieur (> 1 : adversaire qui marque peu ; attaque adverse bornée à 0,2 au minimum).

Les facteurs sont moyennés sur la période ; une journée sans match connu compte pour 1. Le facteur de chaque journée est aussi gardé (notes par journée).

Facteur calendrier affiché par poste : gardien = défensif ; défenseur = `part × offensif + (1 - part) × défensif` (part = `club.defenderCalendarAttackShare`) ; milieu et attaquant = offensif.

### 3.4 Métriques d'un joueur

**Probabilité d'être titulaire (P(jouer))**
- Taux de la fenêtre = (titularisations + entrées en jeu × `data.subAppearanceWeight`) / matchs du club où il était disponible. Les matchs manqués sur blessure ou suspension sont exclus du dénominateur (ils ne disent rien de sa place dans l'équipe). 
- Matchs manqués : raison d'absence MPG du match (blessé, suspendu), et, avec `data.statusHistory` (défaut : activé), toute journée jouée par le club où la liste MPG publiée avant la journée donnait le joueur blessé ou suspendu et où il n'a pas joué (voir [données, 4.4](donnees.md)). Avec ce paramètre, la saison N-1 est corrigée de la même façon (avant, ses matchs manqués n'étaient pas retirés). Backtest `--modeltest … evaluateur` du 2026-12-20 (activé / désactivé) : statut de la journée testée pris dans la liste MPG publiée : Ligue 1 J4-J14 points par fenêtre prévus 0,144 / 0,141 pour 0,155 réels, corrélation 0,526 / 0,524 ; Premier League J4-J16 0,150 / 0,147 pour 0,159, corrélation 0,542 / 0,542. Gain faible : les joueurs souvent blessés sont moins sous-estimés, le classement des joueurs change peu.
- Pondération par l'ancienneté sur les deux saisons (§ 3.1).
- Forme : taux sur les `data.recentMatchCount` dernières journées jouées par le club de la saison en cours (où il était disponible, dans la période couverte par le détail).
- `P = (1 - data.recentStartWeight) × taux de la fenêtre + data.recentStartWeight × taux récent`.
- Statut MPG : × `data.injuredStartFactor` (blessé), × `data.absentStartFactor` (absent), × `data.uncertainStartFactor` (incertain), × (n - 1) / n pour un suspendu (un match manqué sur les n de la période).

**Buts par match** : buts / matchs joués, un penalty comptant `data.penaltyWeight` but, pondérés par l'ancienneté puis lissés vers la moyenne du poste avec `data.goalShrinkMatches` matchs fictifs.

**Passes par match** : pondérées par l'ancienneté, sans lissage (utilisé par le critère « Profil offensif »).

**Note moyenne**
- Saison en cours, corrigée de la chance du club (`data.luckRemoval` > 0) : pour chaque match noté du détail, `chance = luckConceded × (buts encaissés attendus - buts encaissés) + luckScored × (buts marqués - buts marqués attendus)` (attendus = force du club × moyenne de buts). Chaque match corrige sa propre note, avec son poids : note - `luckRemoval` × chance. Les matchs N-1 et ceux hors du détail ne sont pas corrigés.
- Moyenne pondérée par l'ancienneté, puis lissage vers la note moyenne du poste avec `data.ratingShrinkMatches × data.ratingShrinkFactor.<poste>` matchs fictifs.

**Forme (note récente)** : moyenne des notes des `data.recentMatchCount` derniers matchs joués.

**Fiabilité** : `min(1, matchs joués pondérés par l'ancienneté / data.reliableMatchCount)`.

**Buts attendus sur la période** : `P(jouer) × buts par match × nombre de journées de la période × calendrier offensif`.

### 3.5 Évaluateur « Points de match attendus » (`matchpoints`, par défaut)

La note est la contribution attendue du joueur aux points MPG de son équipe par journée, dans la même unité pour tous les postes (pas de normalisation ni de poids de poste).

```
buts évités      = buts moyens × (1 - 1 / calendrier défensif)
note de base     = note - ratingPerGoal × buts/match + conceded[poste] × buts évités
points/journée   = P(jouer) × [ rating[poste] × (note de base - replacement[poste])
                              + goal × buts/match × calendrier offensif ]
note affichée    = points/journée × scale
```

- Gardien : buts ignorés. Joueur sans aucune note (N ni N-1) : on prend la note du remplaçant (contribution de note quasi nulle, au calendrier près).
- La note MPG d'un buteur inclut son but : `ratingPerGoal` en retire la part pour ne pas compter le but deux fois.
- Les valeurs par défaut ont été mesurées avec `--matchtest` en rejouant les matchs MPG réels avec le moteur : +1 point de note d'un titulaire rapporte 0,15 pt de match (G), 0,077 (D), 0,042 (M), 0,047 (A) ; un but réel 0,38 pt.
- Notes par journée : même formule avec les facteurs de chaque journée, **sans** P(jouer) (score s'il joue) ; elles servent à évaluer la paire de gardiens de l'optimiseur.
- Le détail de la fiche joueur affiche la contribution de la note, des buts et la probabilité de jouer.

Paramètres propres (groupe « Valeur en points de match ») :

| Identifiant                  | Défaut | Plage     | Signification / effet                                                                                                                                                                                                         |
| ---------------------------- | ------ | --------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `points.rating.G`            | 0,15   | 0 – 1     | Points de match gagnés par l'équipe pour +1 point de note d'un gardien titulaire.                                                                                                                                             |
| `points.rating.D`            | 0,077  | 0 – 1     | Idem défenseur.                                                                                                                                                                                                               |
| `points.rating.M`            | 0,042  | 0 – 1     | Idem milieu.                                                                                                                                                                                                                  |
| `points.rating.A`            | 0,047  | 0 – 1     | Idem attaquant.                                                                                                                                                                                                               |
| `points.replacement.G/D/M/A` | 4,5    | 2 – 7     | Note de référence d'un remplaçant pris pour presque rien : seul l'écart avec cette note rapporte des points. Plus elle est haute, plus les joueurs moyens valent peu.                                                         |
| `points.conceded.G`          | 0,75   | 0 – 1,5   | Note perdue par but encaissé par son club : traduit le calendrier défensif en note attendue.                                                                                                                                  |
| `points.conceded.D`          | 0,52   | 0 – 1,5   | Idem défenseur.                                                                                                                                                                                                               |
| `points.conceded.M`          | 0,26   | 0 – 1,5   | Idem milieu.                                                                                                                                                                                                                  |
| `points.conceded.A`          | 0,16   | 0 – 1,5   | Idem attaquant.                                                                                                                                                                                                               |
| `points.goal`                | 0,38   | 0 – 1     | Points de match gagnés par but réel.                                                                                                                                                                                          |
| `points.ratingPerGoal`       | 1,25   | 0 – 2     | Part de la note d'un buteur due à son but (retirée de la note moyenne).                                                                                                                                                       |
| `points.leagueGoals`         | 1,3    | 0,5 – 3   | Buts par équipe et par match (traduction du calendrier en buts encaissés évités).                                                                                                                                             |
| `points.scale`               | 300    | 10 – 1000 | Échelle d'affichage : note = points/journée × échelle (100 = un tiers de point par journée). Quasiment sans effet sur les choix (prix et optimiseurs raisonnent en écarts relatifs ou convertissent avec cette même échelle). |

Cet évaluateur utilise aussi tous les paramètres du contexte (§ 3.7), avec des valeurs par défaut propres recalibrées par backtest (`--modeltest evaluateur`) : `club.shrinkMatches` 40, `data.ratingShrinkMatches` 10, `data.goalShrinkMatches` 15, `data.subAppearanceWeight` 0,5, `data.recentStartWeight` 0,5, `data.luckRemoval` 1.

### 3.6 Évaluateur « Critères pondérés » (`weighted`)

1. Pour chaque joueur, chaque critère donne une valeur brute (plus haut = mieux) :

| Critère (id)                              | Valeur brute                                                             | Poids par défaut G / D / M / A |
| ----------------------------------------- | ------------------------------------------------------------------------ | ------------------------------ |
| `startRate` — Titularisation              | P(jouer)                                                                 | 3 / 3 / 2,5 / 2,5              |
| `goalThreat` — Buts / match               | buts par match lissés                                                    | 0 / 1,5 / 3 / 4                |
| `expectedGoals` — Buts attendus (période) | buts attendus sur la période                                             | 0 / 1 / 3 / 4                  |
| `rating` — Note moyenne                   | note lissée (absente si aucune note)                                     | 3 / 1,5 / 1,5 / 1              |
| `form` — Forme récente                    | note des derniers matchs (absente si aucune)                             | 1 / 0,5 / 1 / 1                |
| `calendar` — Calendrier                   | facteur calendrier du poste                                              | 1,5 / 1 / 1,5 / 2              |
| `clubStrength` — Force du club            | attaque du club ; gardien : 1 / max(0,2 ; faiblesse défensive)           | 1,5 / 0,5 / 1 / 1              |
| `offensiveProfile` — Profil offensif      | bonus si latéral (DL) ou milieu offensif (MO) + poids × passes par match | 0 / 1 / 0,5 / 0                |

2. Normalisation par poste et par critère entre 0 et 1 : rang percentile (méthode 0) ou linéaire entre deux quantiles (méthode 1, garde les écarts de niveau ; borné à [0, 1]). Moins de 2 valeurs ou série constante : 0,5. Donnée absente : `normalization.missingValueScore`.
3. Note = 100 × moyenne pondérée (poids critère × poste) des valeurs normalisées, × `(1 - uncertaintyPenalty × (1 - fiabilité))`.

La note est sans unité et propre à chaque poste : le modèle de prix et l'optimiseur appliquent alors leurs poids de poste.

Paramètres propres :

| Identifiant                           | Défaut            | Plage          | Signification / effet                                                                        |
| ------------------------------------- | ----------------- | -------------- | -------------------------------------------------------------------------------------------- |
| `normalization.method`                | 1                 | 0 – 1 (entier) | 0 : rang percentile dans le poste ; 1 : linéaire entre deux quantiles.                       |
| `normalization.lowQuantile`           | 0,05              | 0 – 0,5        | Valeur ramenée à 0 (méthode linéaire).                                                       |
| `normalization.highQuantile`          | 0,97              | 0,5 – 1        | Valeur ramenée à 1 (méthode linéaire).                                                       |
| `normalization.missingValueScore`     | 0,3               | 0 – 1          | Valeur normalisée d'un critère sans donnée (nouveau joueur...).                              |
| `normalization.uncertaintyPenalty`    | 0,3               | 0 – 1          | Part de la note retirée à un joueur sans historique, proportionnelle au manque de fiabilité. |
| `offensiveProfile.ultraPositionBonus` | 0,25              | 0 – 1          | Valeur ajoutée pour un latéral ou un milieu offensif.                                        |
| `offensiveProfile.assistWeight`       | 1                 | 0 – 3          | Poids des passes décisives par match.                                                        |
| `weight.<critère>.<G/D/M/A>`          | tableau ci-dessus | 0 – 10         | Poids du critère pour le poste (affichés en tableau critère × poste).                        |

### 3.7 Paramètres du contexte d'évaluation (communs aux deux évaluateurs)

Chaque évaluateur a sa propre copie de ces paramètres. Défaut : valeur de `weighted` ; entre parenthèses, la valeur par défaut de `matchpoints` quand elle diffère.

Groupe « Données et saisons » :

| Identifiant                       | Défaut                    | Plage           | Signification / effet                                                                                                                                 |
| --------------------------------- | ------------------------- | --------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| `data.historyWindow`              | 30                        | 1 – 76 (entier) | Fenêtre glissante : nombre de dernières journées prises en compte (titularisation, note, buts, a priori de poste), jouées ou non par le joueur, saison N-1 à la suite (§ 3.1). |
| `data.halfLife`                   | 20                        | 0 – 200         | Demi-vie en journées : un match vieux de h journées compte moitié moins. 0 : tous les matchs de la fenêtre comptent autant. |
| `data.recentMatchCount`           | 5                         | 1 – 15 (entier) | Nombre de journées de la forme récente (titularisation et note).                                                                                      |
| `data.recentStartWeight`          | 0,35 (0,5)                | 0 – 1           | Part de la titularisation récente dans P(jouer).                                                                                                      |
| `data.subAppearanceWeight`        | 0 (0,5)                   | 0 – 1           | Une entrée en jeu compte pour cette part d'une titularisation (un joueur entré en jeu a une note MPG).                                                |
| `data.goalShrinkMatches`          | 5 (15)                    | 0 – 30          | Matchs fictifs à la moyenne du poste ajoutés au ratio de buts.                                                                                        |
| `data.ratingShrinkMatches`        | 3 (10)                    | 0 – 30          | Matchs fictifs à la moyenne du poste ajoutés à la note moyenne.                                                                                       |
| `data.ratingShrinkFactor.G/D/M/A` | 1                         | 0 – 30          | Multiplie le lissage de la note pour ce poste (plus la note du poste est imprévisible, plus il faut la tirer vers la moyenne).                        |
| `data.luckRemoval`                | 0 (1)                     | 0 – 1           | Part retirée de la note moyenne de l'effet des buts encaissés / marqués par son club au-delà de son niveau (0 = note brute, 1 = correction complète). |
| `data.luckConceded.G/D/M/A`       | 0,75 / 0,52 / 0,26 / 0,16 | 0 – 1,5         | Note perdue par but encaissé par son club (pour la correction de chance).                                                                             |
| `data.luckScored.G/D/M/A`         | 0,15 / 0,25 / 0,25 / 0,22 | 0 – 1,5         | Note gagnée par but marqué par son club hors ses buts (correction de chance).                                                                         |
| `data.penaltyWeight`              | 1                         | 0 – 1           | Valeur d'un but sur penalty par rapport à un but dans le jeu (0 : penaltys ignorés).                                                                  |
| `data.reliableMatchCount`         | 15                        | 1 – 50          | Matchs (pondérés par l'ancienneté) pour une fiabilité de 100 %. Influence la pénalité d'incertitude de `weighted` et la mention « Échantillon faible ».         |
| `data.injuredStartFactor`         | 0,4                       | 0 – 1           | Multiplicateur de P(jouer) d'un blessé (durée inconnue).                                                                                              |
| `data.absentStartFactor`          | 0,5                       | 0 – 1           | Multiplicateur de P(jouer) d'un absent (sélection, raison personnelle...).                                                                            |
| `data.uncertainStartFactor`       | 0,85                      | 0 – 1           | Multiplicateur de P(jouer) d'un incertain.                                                                                                            |
| `data.statusHistory`              | activé                    | case à cocher   | Retire du taux de titularisation (N et N-1) les journées où MPG donnait le joueur blessé ou suspendu et où il n'a pas joué (historique des statuts publiés). |

Groupe « Clubs et calendrier » :

| Identifiant                        | Défaut | Plage   | Signification / effet                                                                                                                                           |
| ---------------------------------- | ------ | ------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `club.shrinkMatches`               | 6 (40) | 0 – 80  | Sans ClubElo : matchs fictifs à la moyenne du championnat ajoutés à la force des clubs.                                                                         |
| `club.previousSeasonWeight`        | 0,35   | 0 – 1   | Sans ClubElo : poids d'un match N-1 dans la force des clubs.                                                                                                    |
| `club.eloScale`                    | 0,16   | 0 – 0,6 | Force a priori d'après ClubElo : 100 points d'Elo d'écart multiplient l'attaque par exp(valeur) et la faiblesse défensive par exp(-valeur). 0 = ClubElo ignoré. |
| `club.eloShrinkMatches`            | 50     | 0 – 200 | Avec ClubElo : nombre de matchs que « vaut » l'a priori Elo face aux buts réels.                                                                                |
| `club.homeAdvantage`               | 1,15   | 1 – 1,6 | Rapport buts à domicile / buts à l'extérieur.                                                                                                                   |
| `club.defenderCalendarAttackShare` | 0,5    | 0 – 1   | Défenseur : part du calendrier offensif dans son facteur calendrier (affichage et critère `calendar`).                                                          |

### 3.8 Backtest de l'évaluateur (`--modeltest evaluateur`)

À chaque journée réelle G, les données sont tronquées à G (seules les informations antérieures), le contexte est reconstruit et la prévision sur une fenêtre de `horizon` journées est comparée au réel : probabilité de jouer (prévue vs avoir une note / être titulaire), note quand il joue (biais, écart quadratique, pente), buts, effet du calendrier sur la note (pente mesurée vs `points.conceded.*`), points de match par fenêtre (pente, corrélation, quintiles). Une pente < 1 indique des écarts entre joueurs surestimés.

---

## 4. Prix et mises : modèle « Valeur au-dessus du remplaçant » (`valueOverReplacement`)

Méthode classique des drafts aux enchères en fantasy football. En tournoi, ce modèle n'est pas utilisé : chaque joueur éligible a son prix fixe (mise min = conseillée = max), les autres sont indisponibles.

### 4.1 Algorithme

1. **Niveau remplaçant** : par poste, on trie les joueurs par note et on estime le nombre de joueurs achetés dans la ligue : `arrondi(market.draftedPerCoach.<poste> × nombre de coachs)` (au moins 2 coachs). La note du dernier acheté est la note du remplaçant.
2. **Valeur au-dessus du remplaçant** de chaque joueur acheté : `poids du poste × max(0, note - note du remplaçant)^value.exponent`. Le poids du poste est `value.positionWeight.<poste>`, ou 1 si la note est déjà commune à tous les postes (évaluateur `matchpoints`).
3. **Argent libre de la ligue** : `coachs × budget × market.budgetUsage - somme des cotes des joueurs achetés`, réparti au prorata de la valeur : `argent par unité de valeur = argent libre / valeur totale`.
4. **Valeur juste** (pour nous) :
   - au-dessus du remplaçant : `cote + argent par unité × poids du poste × (note - remplaçant)^exposant` ;
   - en dessous : `cote × max(value.belowReplacementFloor, note / note du remplaçant)`.
5. **Prix de marché** :
   - popularité = (rang percentile de la cote dans le poste)^`market.popularityExponent` ;
   - prime = `premiumMin + (premiumMax - premiumMin) × (coachs - 2) / 8` (bornée entre 2 et 10 coachs) ;
   - agressivité du tour : `turn.aggression1`, `turn.aggression2` ou `turn.aggressionLater` ;
   - `prix de marché = cote × (1 + prime × popularité × agressivité)` ;
   - si `market.mpgStats` et le joueur est connu de MPGStats : prix de marché = max(cote, prix médian payé au premier tour dans les ligues de même taille).
6. **Fourchette** :
   - minimum = cote ;
   - conseillée = `marché + bid.bargainShare × (valeur juste - marché)` si la valeur juste dépasse le marché, sinon la valeur juste ; au moins la cote ; +1 si multiple de 5 (`bid.avoidRoundNumbers`, au-dessus de la cote) ;
   - maximum = `valeur juste × (1 + bid.maxOverFair × agressivité)`, au moins la mise conseillée.
7. **Plafond du tour** : on réserve de quoi compléter l'effectif minimal MPG : pour chaque place manquante, la cote des joueurs disponibles les moins chers du poste + `budget.reservePerSlot`. Mise engageable sur un joueur = budget restant - réserve des autres places (sa propre place n'est plus à réserver). Si la cote dépasse ce montant : « Hors budget à ce tour » (le joueur est exclu des optimiseurs). Si le maximum dépasse ce montant, il est plafonné (« Plafonné par le budget du tour ») et la mise conseillée ramenée dans la fourchette.
8. **Commentaires** : « Surcote » si la valeur juste est inférieure à la cote, « Bonne affaire probable » si la valeur juste dépasse le prix de marché de plus de 20 %.

Remarque : l'optimiseur par défaut (`simulated`) n'utilise de ce modèle que le **prix de marché** et l'indicateur « hors budget » ; la valeur juste et la fourchette servent à l'affichage et à l'optimiseur `knapsack`.

### 4.2 Paramètres

| Identifiant                   | Défaut | Plage   | Signification / effet                                                                                                                                |
| ----------------------------- | ------ | ------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| `market.draftedPerCoach.G`    | 2      | 1 – 12  | Joueurs de ce poste achetés en moyenne par coach : fixe le niveau remplaçant. Plus haut = remplaçant plus faible = plus de joueurs ont de la valeur. |
| `market.draftedPerCoach.D`    | 7      | 1 – 12  | Idem défenseurs.                                                                                                                                     |
| `market.draftedPerCoach.M`    | 7      | 1 – 12  | Idem milieux.                                                                                                                                        |
| `market.draftedPerCoach.A`    | 5      | 1 – 12  | Idem attaquants.                                                                                                                                     |
| `market.budgetUsage`          | 0,92   | 0,5 – 1 | Part du budget total de la ligue effectivement dépensée.                                                                                             |
| `market.premiumMin`           | 0,15   | 0 – 2   | Surcoût moyen au-dessus de la cote d'un joueur très demandé, ligue à 2 coachs.                                                                       |
| `market.premiumMax`           | 1,3    | 0 – 3   | Idem, ligue à 10 coachs.                                                                                                                             |
| `market.popularityExponent`   | 2      | 0,5 – 5 | Concentration de la prime sur les joueurs les mieux cotés.                                                                                           |
| `market.mpgStats`             | oui    | booléen | Prix de marché = prix médian observé sur MPGStats quand il est connu.                                                                                |
| `value.exponent`              | 1,4    | 0,5 – 3 | Convexité de la valeur : > 1 valorise davantage les meilleurs joueurs.                                                                               |
| `value.positionWeight.G`      | 0,8    | 0 – 3   | Valeur d'un point de note au-dessus du remplaçant pour ce poste (ignoré avec `matchpoints`).                                                         |
| `value.positionWeight.D`      | 0,6    | 0 – 3   | Idem ; un poids faible pousse à payer les défenseurs près de leur cote.                                                                              |
| `value.positionWeight.M`      | 1      | 0 – 3   | Idem.                                                                                                                                                |
| `value.positionWeight.A`      | 1,2    | 0 – 3   | Idem.                                                                                                                                                |
| `value.belowReplacementFloor` | 0,5    | 0 – 1   | Sous le remplaçant : valeur = cote × max(plancher, note / note du remplaçant).                                                                       |
| `bid.bargainShare`            | 0,3    | 0 – 1   | Part de la bonne affaire misée au-dessus du prix de marché.                                                                                          |
| `bid.maxOverFair`             | 0,1    | 0 – 1   | Dépassement maximal de la valeur juste (× agressivité du tour).                                                                                      |
| `turn.aggression1`            | 1      | 0 – 2   | Multiplicateur de la prime et du dépassement au 1er tour.                                                                                            |
| `turn.aggression2`            | 0,8    | 0 – 2   | Idem au 2e tour.                                                                                                                                     |
| `turn.aggressionLater`        | 0,6    | 0 – 2   | Idem à partir du 3e tour.                                                                                                                            |
| `bid.avoidRoundNumbers`       | oui    | booléen | +1 crédit aux mises conseillées multiples de 5 pour gagner les égalités.                                                                             |
| `budget.reservePerSlot`       | 0      | 0 – 20  | Crédits gardés en plus de la cote minimale pour chaque place encore nécessaire à l'effectif minimal.                                                 |

---

## 5. Effectif optimal

### 5.1 Optimiseur « Sac à dos par poste + diversification » (`knapsack`)

Utilisable seul, et générateur des effectifs candidats de l'optimiseur par défaut.

**Objectif** : maximiser la somme des valeurs des joueurs, où un joueur vaut `note effective × poids du poste × poids de sa place` :
- place : titulaire de la formation cible (poids 1), 1er remplaçant du poste (`bench.first.<poste>`), remplaçants suivants (`bench.other`) ; un remplaçant **non jouable** (P(jouer) < `depth.minStartProbability`) vaut 0 ;
- poids du poste : `weight.<poste>`, ou 1 si la note est commune à tous les postes (`matchpoints`) ;
- note effective : la note ; pour un gardien avec `weighted`, × P(jouer)^`gk.reliabilityExponent` ; pour un défenseur dans une formation à 4 ou 5 défenseurs (avec `matchpoints`), + bonus de défense (0,5 ou 1 point de bonus × `defense.bonusValue` points de match × échelle de la note × P(jouer)).
- **Gardiens** (`gk.rotation`, si les notes par journée sont connues, c.-à-d. avec `matchpoints`) : les deux gardiens sont choisis ensemble ; chaque journée, celui qui a la meilleure affiche (P(jouer) × note de la journée) est titulaire et l'autre ne compte que s'il ne joue pas : `valeur = moyenne sur les journées de max(vA, vB) + (1 - P(titulaire)) × autre`. Un second gardien moyen au calendrier complémentaire est ainsi valorisé. Exactement deux gardiens sont alors achetés.

**Contraintes** : budget (`budget restant - budget.unspent`), effectif minimal MPG par poste (et joueurs déjà possédés, toujours gardés), effectif maximal par poste (`squad.max.<poste>`, borné par la limite par poste de la ligue ; en tournoi, avec `tournament.freeSize`, seuls les titulaires de la formation et un second gardien sont obligatoires et l'effectif total est de 18 au plus ; sinon effectif exact), effectif total maximal de la ligue (quand la somme des maximums par poste le dépasse, la combinaison des postes suit aussi le nombre de joueurs au-delà des minimums), profondeur : au moins `titulaires + depth.<poste>` joueurs jouables par poste, part de budget par poste (`budget.maxShare.<poste>` × budget) et mise totale maximale par ligne (`budget.maxCredits.<poste>`), joueurs par club (`club.maxPlayers`, ou la limite de l'organisateur en tournoi).

**Candidats** (par poste) : les `candidates.perPosition` meilleures notes, les 25 moins chers et les 25 jouables les moins chers (de quoi compléter l'effectif), et les joueurs possédés. Exclus : indisponibles, hors budget du tour, et selon les réglages blessés / absents, suspendus, incertains (sauf s'ils sont déjà possédés). Coût d'un candidat : la mise conseillée (ou la mise max avec `price.basis` = 1) ; 0 pour un joueur possédé.

**Résolution**
1. *Programmation dynamique exacte par poste* (sac à dos 0/1 à trois dimensions) : meilleure valeur pour exactement k joueurs, j joueurs jouables (plafonné au besoin de profondeur) et exactement b crédits. Les candidats sont parcourus par note décroissante, si bien que le k-ième joueur pris occupe le rang k du poste : on connaît son poids de place au moment de le prendre. Les joueurs possédés sont obligatoires.
2. *Combinaison des postes sous le budget* (sac à dos par groupes) : pour chaque poste, on choisit une dépense ; on garde la combinaison de valeur maximale (paires de gardiens à la place de la programmation dynamique pour le poste G si la rotation s'applique).
3. *Recherche locale* : la programmation dynamique ignore les clubs. On applique ensuite le meilleur échange 1 pour 1 (même poste, respectant budget, plafond du poste et profondeur) qui améliore l'objectif complet : valeur - 1000 par joueur au-delà de la limite par club - coût des titulaires du même club. Ce coût est, avec `matchpoints`, la somme sur les paires de titulaires d'un même club de `club.pair.<poste1><poste2>` (points de match par journée × échelle de la note) ; avec `weighted`, `club.starterPairPenalty` par paire. Jusqu'à 200 échanges.

**Tournoi avec peu de joueurs éligibles** (âge, cote, clubs...) : si un poste compte moins de joueurs aptes que de places obligatoires, les places manquantes vont aux mieux notés des joueurs écartés par `exclude.*` (blessés, suspendus...). La profondeur demandée est aussi limitée au nombre de joueurs jouables éligibles du poste. Un message le signale dans les deux cas.

Si aucun effectif ne respecte les contraintes, le plan est déclaré impossible (augmenter les parts de budget max, réduire les effectifs max ou la profondeur).

**Paramètres**

| Identifiant                       | Défaut | Plage             | Signification / effet                                                                                                                                                                                                               |
| --------------------------------- | ------ | ----------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `formation.D`                     | 3      | 3 – 5 (entier)    | Défenseurs titulaires de la formation cible (3-4-3 par défaut).                                                                                                                                                                     |
| `formation.M`                     | 4      | 2 – 5 (entier)    | Milieux titulaires.                                                                                                                                                                                                                 |
| `formation.A`                     | 3      | 1 – 4 (entier)    | Attaquants titulaires.                                                                                                                                                                                                              |
| `defense.bonusValue`              | 0,077  | 0 – 0,3           | Points de match par journée d'un point de bonus de défense sur un défenseur titulaire (+0,5 chacun à 4 défenseurs, +1 à 5). 0 : bonus ignoré. Seulement avec `matchpoints`.                                                         |
| `squad.max.G`                     | 2      | 1 – 12 (entier)   | Effectif maximal au poste (le minimum MPG est toujours respecté).                                                                                                                                                                   |
| `squad.max.D`                     | 10     | 1 – 12            | Idem.                                                                                                                                                                                                                               |
| `squad.max.M`                     | 10     | 1 – 12            | Idem.                                                                                                                                                                                                                               |
| `squad.max.A`                     | 7      | 1 – 12            | Idem.                                                                                                                                                                                                                               |
| `depth.G`                         | 1      | 0 – 5 (entier)    | Remplaçants jouables minimum au-delà des titulaires : une blessure ne doit pas obliger à aligner un joueur qui ne joue jamais.                                                                                                      |
| `depth.D` / `depth.M` / `depth.A` | 2      | 0 – 5             | Idem.                                                                                                                                                                                                                               |
| `depth.minStartProbability`       | 0,4    | 0 – 1             | P(jouer) minimale pour compter comme jouable (et pour entrer dans la shortlist de `simulated`).                                                                                                                                     |
| `depth.inTournament`              | oui    | booléen           | Applique la profondeur aussi en tournoi (effectif fixe pour tout le tournoi).                                                                                                                                                       |
| `tournament.freeSize`             | oui    | booléen           | Tournoi : 18 joueurs au plus, sans minimum par poste (règle MPG) ; deux gardiens sont toujours pris (notre choix). Décoché : exactement 2 G, 6 D, 6 M, 4 A. |
| `gk.rotation`                     | oui    | booléen           | Second gardien choisi selon les affiches (voir plus haut).                                                                                                                                                                          |
| `weight.G`                        | 1      | 0 – 3             | Importance d'un point de note au poste (ignoré avec `matchpoints`).                                                                                                                                                                 |
| `weight.D`                        | 0,6    | 0 – 3             | Idem ; faible = défense peu chère.                                                                                                                                                                                                  |
| `weight.M`                        | 1      | 0 – 3             | Idem.                                                                                                                                                                                                                               |
| `weight.A`                        | 1,2    | 0 – 3             | Idem.                                                                                                                                                                                                                               |
| `bench.first.G`                   | 0,08   | 0 – 1             | Valeur du premier remplaçant du poste (gardien rarement remplacé).                                                                                                                                                                  |
| `bench.first.D`                   | 0,3    | 0 – 1             | Idem.                                                                                                                                                                                                                               |
| `bench.first.M`                   | 0,35   | 0 – 1             | Idem.                                                                                                                                                                                                                               |
| `bench.first.A`                   | 0,35   | 0 – 1             | Idem.                                                                                                                                                                                                                               |
| `bench.other`                     | 0,12   | 0 – 1             | Valeur des remplaçants suivants.                                                                                                                                                                                                    |
| `gk.reliabilityExponent`          | 1      | 0 – 4             | Avec `weighted` : la note d'un gardien est multipliée par P(jouer)^exposant.                                                                                                                                                        |
| `price.basis`                     | 0      | 0 – 1 (entier)    | Mise utilisée pour le budget : 0 = conseillée, 1 = maximale.                                                                                                                                                                        |
| `budget.unspent`                  | 0      | 0 – 200 (entier)  | Crédits à ne pas engager (mercato d'hiver, rattrapage...).                                                                                                                                                                          |
| `budget.maxShare.G`               | 0,15   | 0 – 1             | Part maximale du budget consacrée au poste.                                                                                                                                                                                         |
| `budget.maxShare.D`               | 0,25   | 0 – 1             | Idem (`simulated` la multiplie par défenseurs / 3 pour les défenses à 4 ou 5).                                                                                                                                                      |
| `budget.maxShare.M` / `.A`        | 1      | 0 – 1             | Idem.                                                                                                                                                                                                                               |
| `budget.maxCredits.G`             | 45     | 0 – 1000 (entier) | Total maximal des nouvelles mises sur la ligne, surenchères comprises (0 = pas de plafond). Gardiens plafonnés à 45 : leur note est quasi imprévisible d'après leur moyenne. Un plafond trop bas peut rendre l'effectif impossible. |
| `budget.maxCredits.D/M/A`         | 0      | 0 – 1000          | Idem (pas de plafond).                                                                                                                                                                                                              |
| `exclude.injured`                 | oui    | booléen           | Exclut blessés et absents (sauf déjà possédés).                                                                                                                                                                                     |
| `exclude.suspended`               | non    | booléen           | Exclut les suspendus.                                                                                                                                                                                                               |
| `exclude.uncertain`               | non    | booléen           | Exclut les incertains.                                                                                                                                                                                                              |
| `club.maxPlayers`                 | 3      | 1 – 10 (entier)   | Joueurs maximum d'un même club (contrainte souple très pénalisée). En tournoi : la règle de l'organisateur.                                                                                                                         |
| `club.starterPairPenalty`         | 4      | 0 – 30            | Avec `weighted` : pénalité par paire de titulaires du même club.                                                                                                                                                                    |
| `club.pair.GD`                    | 0,021  | -0,1 – 0,2        | Avec `matchpoints` : points de match perdus par journée quand un gardien et un défenseur titulaires sont du même club (leurs notes montent et baissent ensemble). Mesuré avec `--clubtest`.                                         |
| `club.pair.GM`                    | 0,009  | -0,1 – 0,2        | Gardien + milieu.                                                                                                                                                                                                                   |
| `club.pair.GA`                    | 0      | -0,1 – 0,2        | Gardien + attaquant.                                                                                                                                                                                                                |
| `club.pair.DD`                    | 0      | -0,1 – 0,2        | Défenseur + défenseur.                                                                                                                                                                                                              |
| `club.pair.DM`                    | 0,009  | -0,1 – 0,2        | Défenseur + milieu.                                                                                                                                                                                                                 |
| `club.pair.DA`                    | 0      | -0,1 – 0,2        | Défenseur + attaquant.                                                                                                                                                                                                              |
| `club.pair.MM`                    | 0      | -0,1 – 0,2        | Milieu + milieu.                                                                                                                                                                                                                    |
| `club.pair.MA`                    | 0,009  | -0,1 – 0,2        | Milieu + attaquant.                                                                                                                                                                                                                 |
| `club.pair.AA`                    | 0,015  | -0,1 – 0,2        | Attaquant + attaquant.                                                                                                                                                                                                              |
| `candidates.perPosition`          | 110    | 20 – 300 (entier) | Joueurs considérés par poste (meilleures notes ; s'y ajoutent les moins chers). Plus haut = plus lent, rarement meilleur.                                                                                                           |

### 5.2 Optimiseur « Formations simulées » (`simulated`, par défaut)

Les effets non additifs (seuil du bonus de défense, remplaçants qui entrent, choix de la formation selon les affiches, capitaine) sont mesurés en simulant des matchs au lieu d'être modélisés joueur par joueur.

Il utilise une **copie privée** de l'optimiseur `knapsack` dont il recopie les réglages à chaque calcul (les réglages affichés de `knapsack` s'appliquent donc aussi ici, sauf la formation et les ajustements décrits ci-dessous), et l'optimiseur de compo de la journée (réglages de l'onglet Composition).

**Étape 0 — Shortlist (ligues, `shortlist.enabled`)**
- Par poste, les joueurs disponibles et dans le budget du tour sont triés par prix de marché croissant (prix de marché = max(1, cote, prix de marché du modèle de prix)).
- La « frontière » est la meilleure note de joueur jouable obtenable à ce prix ou moins. Un joueur jouable (P(jouer) ≥ `depth.minStartProbability`), de note > 0, est gardé si `note ≥ frontière - shortlist.tolerance × |frontière|` : il est presque aussi bon que tout ce qu'on peut avoir pour son prix.
- Les 4 joueurs les moins chers de chaque poste sont ajoutés comme bouche-trous (pour compléter l'effectif minimal).
- Les autres joueurs sont exclus ; les joueurs gardés sont achetés au prix de marché.
- Réserve : `bids.reserve × budget restant` n'est pas engagé au prix de marché (il financera les surenchères).

**Étape 1 — Candidats** : `knapsack` est lancé pour chaque formation (3-4-3, 3-5-2, 4-3-3, 4-4-2, 4-5-1, 5-3-2, 5-4-1) et, si `hybrids`, pour des effectifs polyvalents (titulaires valorisés pour deux formations : 3-4-3 / 5-3-2 ⇒ 5-4-3, 3-4-3 / 4-3-3 ⇒ 4-4-3, 4-3-3 / 5-3-2 ⇒ 5-3-3). La part de budget max des défenseurs est multipliée par défenseurs / 3. Les effectifs identiques sont fusionnés (« 3-4-3, 4-4-2 »).

**Étape 2 — Effectifs de référence** : les premiers candidats des familles 3-4-3, 4-3-3 et 5-3-2 (hors polyvalents), ou à défaut le premier candidat.

**Étape 3 — Matchs simulés** : chaque candidat joue les `gameweeks` premières journées de la période contre chaque effectif de référence. À chaque match, l'optimiseur de compo (mode rapide, `simulations` scénarios) choisit formation, remplacements tactiques et capitaine, et donne les points de match attendus. Terrain (`side`) : calendrier MPG réel s'il est connu, sinon domicile et extérieur alternés (une dernière journée impaire est jouée des deux côtés avec un poids ½) ; ou toujours domicile / extérieur. Égalités de note : l'équipe à domicile, sauf ligue aller simple ou tournoi (l'attaquant). Les candidats sont classés par points de match moyens par journée. Un joueur suspendu manque la première journée simulée seulement, puis il est de retour (hypothèse : un seul match de suspension ; un rouge direct sanctionné de plusieurs matchs est donc un peu surévalué).

Bruit de simulation : deux candidats sont déclarés à égalité (« = ») si leur écart est inférieur à `2 × 1,3 × √(2 / (simulations × matchs))` (écart-type d'un match MPG ≈ 1,3 point).

**Étape 4 — Mises (ligues, avec shortlist)**, pour chaque candidat :
- *Valeur d'un crédit* : baisse de l'objectif du sac à dos quand on retire 10 % du budget, divisée par les crédits retirés.
- *Perte si une cible nous échappe* : l'effectif est reconstruit sans elle ; avec `bids.lossDraws` > 0 (et mises au gain attendu), la perte est moyennée sur des tirages où d'autres joueurs (hors effectif visé) sont partis chez un adversaire au même tour, avec leur taux d'achat MPGStats × `bids.competition` (5 % si inconnu) ; si la shortlist ne suffit plus, on complète parmi tous les joueurs libres au prix de marché. Perte en crédits = perte d'objectif / valeur d'un crédit. Une cible irremplaçable (effectif impossible sans elle) reçoit la perte de la cible remplaçable la plus précieuse. Le repli (meilleur nouveau joueur du poste dans l'effectif reconstruit) est affiché.
- *Perte affichée, repli et mise maximale* (avec `bids.lossDraws` > 0 et mises au gain attendu) : recalculés à la fin, aux mises définitives de chaque candidat ; la perte ci-dessus ne sert que de point de départ aux mises. Chaque marché simulé (règles de la recherche conjointe, voir encheres.md) est joué deux fois, cible gagnée à sa mise puis perdue : les joueurs achetés par les adversaires à ce tour (taux d'achat MPGStats) ne sont plus des remplaçants, les autres cibles sont gagnées ou non selon leur mise, et les replis sont disputés au tour suivant. Perte en crédits = écart moyen d'objectif / valeur d'un crédit dans ces mêmes marchés (une fois les stars parties, un crédit achète moins), au plus le budget restant. Repli : le remplaçant du poste le plus fréquent. Mise maximale : mise + perte, sans dépasser les crédits non engagés, le plafond de la ligne ni le plafond par joueur. Ces pertes ne servent pas à miser : mesuré le 22 décembre 2026 (Premier League et Ligue 1, 8 coachs, tour 1), miser à partir d'elles donne des effectifs légèrement moins bons, la recherche conjointe tenant déjà compte des départs du tour.
- *Mises au gain attendu* (`bids.optimal`, par défaut) : la cible vaut `V = prix de marché + perte`. Pour chaque mise b entre la cote et min(V, plafond par joueur), `P(b) = max(0, 1 - bids.competition × (1 - P_MPGStats(gagner | b, tour, taille de ligue)))` (joueur inconnu de MPGStats : enchères synthétiques centrées sur le prix de marché). On calcule le maximum de `P(b) × (V - b) - λ × b`, puis on retient la plus haute mise dont la valeur reste à moins de `bids.flatTolerance` (5 %) du gain maximal : sur une courbe plate, quelques crédits de plus achètent des chances de l'emporter pour un coût d'opportunité négligeable. Une enchère perdue ne coûte rien (les crédits reviennent au tour suivant). Le budget (budget du plan + réserve) et les plafonds de ligne (`budget.maxCredits`) sont respectés par des « prix du crédit » λ (global) et μ (par ligne) ajustés par dichotomie (multiplicateurs de Lagrange). Puis +1 aux mises multiples de 5 si budget et plafond le permettent. Mise maximale conseillée (sans tirages de perte) : la valeur V (au-delà on y perd), dans le plafond de la ligne et le plafond par joueur.
- *Mises simples* (`bids.optimal` désactivé) : `mise = prix de marché + bids.lossShare × perte en crédits`, surenchères réduites proportionnellement pour tenir dans le budget non engagé (réserve comprise), les lignes plafonnées ne prenant que leur marge ; mise maximale = prix de marché + perte entière.
- `bids.maxPlayerShare` > 0 : aucune mise ne dépasse cette part du budget restant.

**Tournoi : bancs plus courts.** Avec `tournament.freeSize`, chaque formation est aussi essayée avec un « banc court » (au moins un remplaçant jouable par ligne de champ) et « sans banc » imposé, toujours avec deux gardiens (jouables selon `depth.G`). Ce sont les matchs simulés qui arbitrent entre un banc fourni et de meilleurs titulaires. Mesure du 2026-12-26 (tournois simulés L1, PL, Liga, Serie A, 4 journées, 4000 scénarios indépendants, contre 18 joueurs exactement) : +0,042 point par match en moyenne, +0,013 avec une présence plafonnée à 90 %, +0,002 à 85 %. Avec un seul gardien, le gain était de +0,050 / +0,033 / +0,038 : le second gardien jouable est une assurance (tournoi lancé, en ajouter un coûte un joker transfert), payée environ 10 à 18 crédits.

**Étape 1 bis — Stratégie sans la star** (`star.enabled`, ligues avec shortlist). Pour chaque formation, si la cible la plus chère de l’effectif (prix de marché, joueur non encore possédé) coûte au moins `(1 + star.gap)` fois le deuxième prix de l’effectif, un candidat supplémentaire « <formation> sans <joueur> » est construit sans elle. Le sac à dos y place les crédits libérés sur d’autres joueurs, puis les mises au gain attendu les redistribuent en surenchères. Pendant les étapes de mises, ce candidat ne peut pas racheter la star (au tour suivant, en revanche, la reconstruction peut l’acheter si elle est restée libre). Il affronte le plan avec la star sur les mêmes marchés et les mêmes références ; il ne sert jamais de référence.

**Étape 4 bis — Optimisation conjointe**. La recherche locale teste les retraits, les substitutions et les transferts de crédits. Elle redéploie aussi les crédits d'une cible abandonnée sur un ou deux nouveaux joueurs, à tout poste (`joint.newcomers`). Elle compare les effectifs reconstruits après deux tours concurrents, puis contrôle la proposition sur des marchés indépendants. Voir [le modèle d’enchères](encheres.md).

**Étape 4 ter — Bouche-trous** (`fillers.lastTurn`, tour 1 par défaut). MPG refuse de valider un tour, même le premier, si joueurs possédés + mises sont sous l'effectif minimal (2 G, 6 D, 6 M, 4 A). Un remplaçant non jouable (P(jouer) < `depth.minStartProbability`) pris pour atteindre ce minimum sera pourtant encore libre au tour suivant. Les 10 joueurs jouables du même poste au meilleur produit note × chance de les avoir à leur cote sont donc essayés à sa place sur 32 marchés simulés communs ; celui qui améliore le plus l'effectif final (après le tour de repli) est tenté à sa cote. Il doit respecter le budget, le plafond de la ligne et `club.maxPlayers`. Si aucun ne convient, le bouche-trou reste : le nombre de joueurs par poste ne change jamais. Les explications listent les joueurs remplacés et gardés.

**Étape 4 quater — Joueurs qui partent tôt** (`early.preference`, 0,2 par défaut, 0 = désactivé ; tous les tours). Entre plusieurs cibles, préfère celles qu'un adversaire risque d'acheter à ce tour : r = taux d'achat MPGStats du tour parmi les ligues où le joueur est encore libre (tours 1 à 3 ; au-delà, celui du tour 3), × `bids.competition`, 5 % si le joueur est inconnu. Deux effets :
- *Choix des cibles* : l'effectif de chaque formation (étape 1) et les nouveaux joueurs de la recherche conjointe sont choisis avec la note × (1 + `early.preference` × r). La note affichée, la valeur qui fixe les mises et les points simulés gardent la vraie note.
- *Échange* : un ou deux remplaçants (parmi les 5 moins disputés, hors gardiens) laissent leur place à un joueur mieux noté et plus disputé qu'eux, à tout poste, tenté à sa cote avec leurs crédits. Gain = écart d'objectif de l'effectif final (tours de repli compris) + préférence × chance de remporter la mise. L'échange est choisi sur 16 marchés et doit aussi gagner sur 64 autres ; deux échanges au plus par effectif. Il respecte l'effectif minimal, le budget, les plafonds de ligne et `club.maxPlayers`. Les explications listent les échanges. Mesure du 2026-12-22 (tour 1, 6 coachs, 200 marchés communs), 0,2 contre 0 : +0,032 ± 0,005 point par journée en moyenne sur 6 formations en Ligue 1, +0,019 ± 0,004 sur 10 en Ligue 2 ; pas de gain démontré sur la meilleure formation. À 0,5, pas de gain démontré en Ligue 2. Tours suivants non mesurés.

**Étape 4 quinquies — Crédits non misés** (`bids.spreadFromTurn`, tour 2 par défaut, 0 = désactivé). Les étapes précédentes comptent un crédit économisé pour un crédit, quel que soit le tour. À partir de ce tour, les crédits laissés de côté sont donc répartis sur les mises : chaque hausse retenue est celle qui augmente le plus la chance de l'emporter par crédit, toutes hausses finançables comparées. Le budget, `budget.unspent`, les plafonds de ligne et `bids.maxPlayerShare` sont respectés ; rien n'est ajouté quand aucune chance n'augmente. La répartition précède l'étape 5, qui juge donc les mises proposées ; les explications listent les hausses. Rejoué sur nos 17 ligues (31 décembre 2026, hausses de 5 crédits au plus par pas, sans suivre l'effet sur les tours suivants) : 5 joueurs de plus à partir du tour 2 ; la médiane des crédits non misés était de 0 ou 0,5 selon le tour, mais environ un tour sur quatre en laissait 5 ou plus.

**Étape 5 — Risque des enchères**. Avec la shortlist, les mises au gain attendu et `risk.enabled`, chaque stratégie affronte les mêmes offres adverses sur `risk.draws` marchés. Le simulateur rejoue `risk.matches` issues par stratégie sur le terrain. Chaque marché a ses propres scénarios de match, communs à toutes les stratégies ; la compo est choisie sur `risk.simulations` scénarios et notée sur les suivants (la noter sur ceux du choix la surestimait d'environ 0,05 pt). Le hasard des enchères domine celui des matchs : mesuré le 22 décembre 2026 (Ligue 1, 6 coachs), l'écart entre deux formations est connu à ±0,06 pt avec 12 marchés et ±0,02 pt avec 100. Le « = » du classement compare l'écart avec le premier à sa marge d'erreur à 95 % sur ces marchés communs. Le nombre d’échecs de reconstruction est prioritaire. À nombre égal, les points de match moyens ajustés du risque départagent le plan initial et la proposition, puis les candidats. L’infobulle montre les points avant ajustement.

**Résultat** : le meilleur candidat devient l'effectif retenu ; tous les candidats restent consultables dans le classement (points, points si toutes les enchères sont remportées, enchères remportées en moyenne, note perdue, mises). Les messages résument formation retenue, shortlist, mises, risque et temps de calcul.

**Paramètres**

| Identifiant           | Défaut | Plage               | Signification / effet                                                                                                                                                                         |
| --------------------- | ------ | ------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `gameweeks`           | 6      | 1 – 10 (entier)     | Premières journées de la période jouées par chaque candidat (bornées par la durée de la compétition). Plus = plus lent, plus représentatif du calendrier.                                     |
| `simulations`         | 800    | 100 – 5000 (entier) | Scénarios par match simulé. Plus = moins de bruit, plus lent.                                                                                                                                 |
| `side`                | 0      | 0 – 2 (entier)      | Terrain : 0 calendrier MPG réel s'il est connu, sinon alterné ; 1 toujours à domicile ; 2 toujours à l'extérieur.                                                                             |
| `hybrids`             | oui    | booléen             | Ajoute les effectifs polyvalents (deux formations).                                                                                                                                           |
| `threads` | 0 | 0 – 64 (entier) | Threads de calcul : matchs simulés, mises, recherche conjointe et risque sont répartis par candidat (et par match pour l'arbitrage initial). 0 : nombre de cœurs. Le résultat ne dépend pas du nombre de threads ; les messages donnent le temps de chaque étape. |
| `shortlist.enabled`   | oui    | booléen             | Ligues : shortlist au prix de marché, effectif pioché dedans, mises selon la perte si la cible échappe. Désactivé : effectifs du sac à dos aux mises du modèle de prix, sans mises ni risque. |
| `shortlist.tolerance` | 0,10   | 0 – 0,5             | Un joueur jouable reste dans la shortlist si sa note atteint (1 - tolérance) × la meilleure note disponible au même prix de marché ou moins.                                                  |
| `bids.reserve`        | 0,08   | 0 – 0,3             | Part du budget non engagée au prix de marché, pour financer les surenchères.                                                                                                                  |
| `bids.lossShare`      | 0,5    | 0 – 1               | Mises simples : part de la perte (en crédits) ajoutée au prix de marché.                                                                                                                      |
| `bids.optimal`        | oui    | booléen             | Mise qui maximise chance de l'emporter × (valeur de la cible - mise), d'après MPGStats.                                                                                                       |
| `bids.flatTolerance`  | 0,05   | 0 – 0,3             | Parmi les mises dont le gain attendu est à moins de cette part du meilleur, la plus haute est retenue (0 : gain strictement maximal).                                                       |
| `bids.maxPlayerShare` | 0      | 0 – 1               | Garde-fou : mise maximale sur un joueur en part du budget restant (0 : pas de limite).                                                                                                        |
| `bids.competition`    | 1      | 0,5 – 2             | Multiplie les taux d'achat MPGStats : au-dessus de 1, on se croit moins seul sur chaque joueur (mises plus hautes, risque plus grand).                                                        |
| `bids.early`          | activé | case à cocher       | « J'enchéris tôt » : à mise égale, MPG retient l'offre la plus ancienne (238 égalités sur 238, 22 divisions, décembre 2026) ; nos égalités sont donc gagnées. Décoché : égalités partagées au hasard. |
| `bids.lossDraws`      | 20     | 0 – 200 (entier)    | Marchés simulés pour la perte si une cible échappe (remplaçants partis chez un adversaire). 0 : remplaçants toujours disponibles. Impact sur le temps de calcul.                                 |
| `bids.spreadFromTurn` | 2 | 0 – 10 (entier) | À partir de ce tour, les crédits non misés vont là où ils augmentent le plus la chance de l'emporter. 0 : désactivé. |
| `fillers.lastTurn` | 1 | 0 – 10 (entier) | Jusqu'à ce tour, un remplaçant non jouable pris pour l'effectif minimal laisse sa place à un joueur jouable du même poste tenté à sa cote, si l'effectif final y gagne. 0 : désactivé. |
| `early.preference` | 0,2 | 0 – 1 | Préférence aux joueurs qui partent tôt : note × (1 + réglage × chance d'être acheté à ce tour par un adversaire) au moment de choisir les cibles, et échange d'un ou deux remplaçants peu disputés contre un meilleur joueur. 0 : désactivé.
| `joint.newcomers` | 5 | 0 – 20 (entier) | Défenseurs, milieux et attaquants jouables (par poste) qui peuvent entrer dans les mises quand une cible est abandonnée. 0 : pas de redéploiement. |
| `star.enabled` | oui | booléen | Ajoute le candidat sans la cible la plus chère quand elle domine nettement le deuxième prix. |
| `star.gap` | 0,35 | 0 – 2 | Écart minimal : prix de la star ≥ (1 + écart) × deuxième prix de l’effectif. |
| `risk.enabled`        | oui    | booléen             | Classe les candidats en tenant compte des enchères perdues.                                                                                                                                   |
| `risk.draws`          | 100    | 20 – 1000 (entier)  | Issues de mercato tirées par candidat.                                                                                                                                                        |
| `risk.matches` | 100 | 4 – 1000 | Marchés rejoués en matchs, plafonnés à risk.draws. |
| `risk.simulations` | 200 | 100 – 2000 | Scénarios pour choisir la compo de chaque match rejoué, puis autant d'autres pour la noter. |
| `risk.aversion`       | 0      | 0 – 2               | Pénalité supplémentaire sur la queue de distribution (10 % pires issues). 0 : seule l'espérance compte ; à augmenter si seule la première place compte.                                       |

---

## 6. Points d'attention

- Les notes des deux évaluateurs ne sont pas dans la même unité : changer d'évaluateur change le sens des poids de poste (`value.positionWeight.*`, `weight.*`, `club.starterPairPenalty`), qui ne s'appliquent qu'avec `weighted`.
- La simulation de matchs de `simulated` utilise les prévisions de l'optimiseur de compo (ses propres paramètres), pas les notes de l'évaluateur : l'évaluateur influence la génération des candidats (sac à dos), le simulateur départage.
- Les tirages aléatoires (perte, risque) utilisent des graines fixes : à données et réglages égaux, le résultat est reproductible.
- `budget.unspent` est plafonné à 200 : la réserve de `bids.reserve` s'y ajoute et peut être tronquée si l'utilisateur garde déjà beaucoup de crédits.
