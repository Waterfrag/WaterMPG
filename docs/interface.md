# WaterMPG – Guide de l'interface

[Ajouts du 17 décembre 2026 — simulation, validation et post mortem](decision.md)

WaterMPG est une aide à la décision pour MPG (Mon Petit Gazon) : préparation du mercato,
préparation de la composition de chaque journée, suivi du match en direct et analyse a
posteriori (post mortem). **L'application ne modifie jamais rien sur MPG** : elle lit les
données (API MPG, statistiques publiques, ClubElo) et propose ; les enchères et les compos
sont à reporter à la main dans l'application MPG.

---

## 1. Démarrage et connexion

### Token MPG
Au premier lancement, seule la fenêtre **« Token MPG »** est affichée.

- Coller le token d'authentification MPG dans le champ *Token*, puis **Entrée** ou **Valider**.
- La connexion est testée immédiatement en chargeant la liste de vos compétitions (appel
  synchrone : l'interface est figée une à deux secondes).
- En cas d'échec, le message d'erreur s'affiche sous le champ et le token n'est pas mémorisé.
- En cas de succès, le token est enregistré dans `WaterMPGData/token.txt` (en clair) et
  l'interface principale apparaît.

Aux lancements suivants, la connexion est tentée automatiquement avec le token mémorisé ; la
fenêtre de saisie ne réapparaît que si ce token est refusé (le message
« Le token enregistré n'a pas permis de se connecter » indique alors la cause).

Pour changer de token : supprimer `WaterMPGData/token.txt` (ou le remplacer) puis relancer.

### Disposition des fenêtres
Une fois connecté, les panneaux sont ancrés ainsi :

| Zone             | Panneaux                                                                                                                                                                 |
| ---------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Gauche, haut     | **Mes compétitions**                                                                                                                                                     |
| Gauche, bas      | **Paramètres**                                                                                                                                                           |
| Centre (onglets) | **Mercato**, **Préparation du match**, **Match en direct**, **Post mortem**, **Post mortem - Match**, **Post mortem - Compos optimales**, **Post mortem - Statistiques** |
| Droite, haut     | **Joueur**                                                                                                                                                               |
| Droite, bas      | **Effectif optimal**                                                                                                                                                     |

Les panneaux peuvent être déplacés / redockés librement. Menu **Affichage > Réinitialiser la
disposition** pour revenir à la disposition d'origine. La position et l'état (maximisé) de la
fenêtre principale sont retenus d'une session à l'autre.

### Menus
- **Fichier** : vide pour l'instant.
- **Paramètres**
  - *Recalcul automatique* : si coché, toute modification d'un paramètre ou du contexte de
    ligue relance le calcul (même case que dans le panneau Paramètres). Décoché par défaut : le calcul est long, on modifie plusieurs réglages puis on clique sur *Recalculer*.
  - *Recalculer* : relance le pipeline (évaluation, cotation, effectif) sur les données chargées.
  - *Recharger les paramètres* : relit `settings.json` (utile après une modification à la main)
    puis recalcule.
- **Affichage** : met au premier plan Mercato, Préparation du match, Match en direct, Analyse de ligue, Championnats, ou
  l'onglet correspondant à l'**étape en cours de la ligue** ; ouvre les fenêtres post mortem
  (elles sont fermables) ; réinitialise la disposition.

---

## 2. Charger une compétition : panneau « Mes compétitions »

Le panneau propose trois façons de charger des données. Un seul chargement a lieu à la fois :
un clic pendant un chargement est ignoré.

### 2.1 Simulation sans ligue
Choisir un championnat (Ligue 1, Premier League, Liga, Ligue 2, Serie A, Ligue des champions,
Ligue Super) puis **Simuler**. Crée une ligue fictive sur les données publiques du
championnat : utile pour préparer un mercato avant de créer ou rejoindre une ligue. Le
contexte (nombre de coachs, budget, tour de mercato…) se règle ensuite dans l'onglet Mercato.
Pas de préparation de match ni de live pour une simulation.

### 2.2 Tournois : équipe optimale
Pour les tournois à prix fixes, l'application cherche le meilleur effectif pour le budget, en
respectant les contraintes du tournoi.

- **Tournoi fictif** : championnat, *Budget* (18 à 2000), *Max par club* (0 = pas de limite),
  puis **Simuler**. Tous les joueurs du championnat sont proposés au prix de leur cote, effectif
  de 18 joueurs.
- **Tournoi par identifiant** : saisir le code MPG (`UWRRJMHX`), l'identifiant `mpg_tournament_...`
  ou un lien qui le contient, puis **Calculer**. Inutile d'être inscrit : MPG n'inscrit un coach
  qu'au premier enregistrement d'une équipe (au moins un joueur), et le tournoi n'apparaît dans
  *Mes ligues et tournois* qu'ensuite.
- **Tournois publics** : **Afficher / Actualiser les tournois publics** liste les tournois
  ouverts (nom, championnat, nombre de coachs, délai avant le début). Cliquer une ligne lance
  le calcul pour ce tournoi ; l'infobulle rappelle son identifiant. La liste est lue en
  arrière-plan (« Lecture en cours... ») ; si MPG ne répond pas à temps, les tournois déjà reçus sont
  affichés avec un avertissement.

### 2.3 Mes ligues et tournois
Liste des compétitions de votre compte MPG (une tuile par ligue / tournoi). Cliquer une tuile
la charge ; la compétition chargée reste surlignée. **Actualiser** recharge la liste ; en cas
d'erreur, **Réessayer**.

### 2.4 Ce qui se passe au chargement
- Le chargement tourne en arrière-plan ; l'onglet **Mercato** affiche la progression
  (étape en cours, barre) et un bouton **Annuler**. Les données précédentes restent en mémoire
  jusqu'à l'arrivée des nouvelles.
- Les réponses de l'API sont mises en cache dans `WaterMPGData/cache` ; un rechargement est
  donc beaucoup plus rapide (option *Forcer le rafraîchissement* pour ignorer le cache, voir
  Mercato).
- À l'arrivée des données :
  - les **corrections manuelles** du championnat sont réappliquées ;
  - le pipeline est recalculé (évaluation + cotation, et en phase mercato l'effectif optimal en
    arrière-plan) ;
  - l'onglet de l'**étape en cours** est mis au premier plan : *Mercato* (mercato en cours ou
    simulation), *Préparation du match* (saison en cours, prochaine journée à préparer),
    *Match en direct* (journée en cours ou saison terminée) ;
  - pour une vraie ligue ou un vrai tournoi, les fenêtres **post mortem** s'ouvrent et
    l'analyse de la même compétition démarre (sauf si elle est déjà chargée).
- En cas d'échec : message « Chargement impossible » en haut de l'onglet Mercato, avec
  **Réessayer**.

---

## 3. Onglet « Mercato »

### 3.1 En-tête
Nom de la compétition et source des données. Pour un tournoi : rappel « prix fixes »,
contraintes de l'organisateur et nombre de joueurs éligibles.

### 3.2 Contexte de la ligue et du mercato (section repliable)
Valeurs lues sur MPG, **modifiables** pour simuler ou corriger. La modification est prise en
compte à la fin de la saisie (et relance le calcul si le recalcul automatique est actif).

| Champ                          | Effet                                                                                                                |
| ------------------------------ | -------------------------------------------------------------------------------------------------------------------- |
| Coachs                         | Nombre de coachs : concurrence au mercato, durée de la ligue.                                                        |
| Budget initial                 | Budget de départ de chaque coach.                                                                                    |
| Tour de mercato                | Influence l'agressivité des mises conseillées.                                                                       |
| Budget restant                 | Plafond des mises, moins la réserve nécessaire pour compléter l'effectif minimal.                                    |
| 1re journée / Dernière journée | Journées réelles couvertes par la compétition (playoffs compris) ; le nombre de journées et de playoffs est affiché. |
| Effectif minimal G / D / M / A | Nombre minimal de joueurs par poste.                                                                                 |
| Effectif max                   | Effectif total maximal (30 par défaut ; option de ligue « Limiter les effectifs », offres du tour comprises). La limite lue de la ligue est rappelée à côté. |

Sont aussi affichés : joueurs déjà dans votre effectif, joueurs pris par d'autres coachs.

Pendant un tour de mercato de ligue, une ligne bleue sous le nom de la compétition (hors du
cadre repliable) résume **vos offres en cours** lues sur MPG : nombre de joueurs, total engagé,
reste sur le budget restant. Elles sont lues au chargement : après les avoir modifiées sur MPG,
cliquez **Recharger**. Le budget restant ne déduit pas ces offres (elles ne sont pas encore payées).

Boutons et options :
- **Restaurer les valeurs chargées** : annule toutes les modifications du contexte.
- **Forcer le rafraîchissement** : le prochain chargement ignore le cache local.
- **Détail match par match** : une requête par joueur (lent au premier chargement, puis en
  cache) ; titularisations et notes récentes plus précises, tireurs de penaltys.
- **Recharger** : recharge la compétition avec ces options.
- **Avertissements (n)** : problèmes rencontrés au chargement (données manquantes…).

### 3.3 Filtres
Poste (tous / G / D / M / A), recherche texte (nom ou club), et cases :
- *Disponibles* : masque les joueurs déjà achetés par d'autres coachs ;
- *Recommandés* : masque les joueurs dont la valeur estimée est inférieure à la cote ;
- *Effectif optimal* : seulement les joueurs de l'effectif proposé ;
- *Mes offres* (seulement si vous avez des offres en cours) : seulement les joueurs sur lesquels
  vous avez misé, quels que soient les filtres *Incertains* et *Surcotés* ;
- *Incertains* (coché par défaut) : affiche les joueurs incertains, blessés, suspendus ou absents
  (statut MPG ou correction manuelle). Décoché, ils sont masqués. Affichage seulement : leur
  prise en compte dans l'effectif optimal dépend des paramètres `exclude.*` de l'optimiseur ;
- *Surcotés* (coché par défaut) : affiche les joueurs dont le commentaire est « Surcoté »
  (valeur estimée inférieure à la cote, joueur dans le budget du tour). Décoché, ils sont
  masqués ; affichage seulement. *Recommandés* masque en plus les surcotés hors budget.

Le nombre de joueurs affichés est indiqué à droite.

### 3.4 Tableau des joueurs
Toutes les colonnes sont triables (clic sur l'en-tête), redimensionnables, réordonnables et
masquables (clic droit sur l'en-tête). Les deux premières colonnes restent visibles au
défilement horizontal. Cliquer une ligne sélectionne le joueur (panneau **Joueur**). Les
joueurs pris par d'autres coachs ou hors budget sont grisés.

| Colonne           | Signification                                                                                                                                                                     |
| ----------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| (statut)          | *Possédé* (dans votre effectif), *Offre* (offre en cours ; *Offre+Cible* s'il est aussi dans l'effectif optimal), *Cible* (dans l'effectif optimal), *Pris* (acheté par un autre coach). |
| Joueur, Club      |                                                                                                                                                                                   |
| Poste             | Poste MPG (G/D/M/A) et poste détaillé entre parenthèses.                                                                                                                          |
| État              | Statut MPG s'il n'est pas disponible : blessé, absent (rouge), suspendu, incertain (orange). Tient compte des corrections manuelles.                                              |
| Cote              | Cote MPG (mise minimale).                                                                                                                                                         |
| Note              | Note de l'évaluateur (tri par défaut). Avec l'évaluateur « Points de match attendus », c'est le gain de points de match par journée ; avec « Critères pondérés », une note 0–100. |
| Titu.             | Probabilité d'être titulaire.                                                                                                                                                     |
| Buts att.         | Buts attendus sur la période.                                                                                                                                                     |
| Note MPG          | Note MPG moyenne attendue (« - » si inconnue).                                                                                                                                    |
| Calend.           | Facteur calendrier (> 1 : calendrier favorable).                                                                                                                                  |
| Fiab.             | Fiabilité des données (volume de matchs observés).                                                                                                                                |
| Min / Cible / Max | Fourchette de mise conseillée (jamais sous la cote).                                                                                                                              |
| Ma mise           | Votre offre en cours sur MPG : verte dans la fourchette, orange au-dessus du max, bleue sous le min (risque de perdre le joueur) ; l'écart est donné au survol.                    |
| Valeur            | Valeur estimée du joueur pour votre effectif.                                                                                                                                     |
| Marché            | Prix de marché estimé (ce que les autres coachs paieraient).                                                                                                                      |
| Commentaire       | Explication courte de la recommandation.                                                                                                                                          |

---

## 4. Panneau « Effectif optimal »

Effectif proposé par l'optimiseur d'effectif (onglet *Effectif* des Paramètres). Le calcul
tourne en arrière-plan : en phase mercato il est relancé à chaque recalcul ; une fois la
saison lancée (ou pour un tournoi rejoint), seulement à la demande.

- **Optimiser** : lance le calcul de l'effectif, seul moyen de le déclencher (rien n'est calculé au chargement ni après une modification ; un clic pendant un calcul le relance à son retour).
  *Optimisation en cours…* s'affiche pendant le calcul.
- **Copier les mises** : copie dans le presse-papiers la liste des joueurs à acheter
  (poste, nom, club, mise), pour la formation affichée.
- Messages de l'optimiseur (contraintes impossibles…) en orange, dans une section **Explications (n)** repliable (état mémorisé ; ouverte d'office si aucun effectif n'est possible).

**Classement des formations** (optimiseur « Formations simulées ») : une ligne par effectif
candidat, cliquable pour afficher son détail.

| Colonne       | Signification                                                                                                                                                                                                                                                                                 |
| ------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Formation     | Libellé de l'effectif candidat ; *(retenu)* pour le premier.                                                                                                                                                                                                                                  |
| Pts / journée | Points de match attendus par journée, compte tenu des enchères perdues. Infobulle : courbe lissée des issues des enchères (un trait par tirage ; `risk.matches` règle leur nombre, chaque tirage = enchères gagnées ou perdues, autres joueurs partis chez les adversaires), points si toutes les enchères sont remportées, nombre moyen d'enchères gagnées. |
| =             | À égalité avec le premier (écart inférieur à sa marge d'erreur).                                                                                                                                                                                                                           |
| Coût          | Total des mises.                                                                                                                                                                                                                                                                              |
| D / M / A     | Crédits dépensés par ligne.                                                                                                                                                                                                                                                                   |

Puis le résumé (mises / budget, buts attendus des titulaires, nombre de joueurs et crédits
par poste) et le **tableau de l'effectif** :

| Colonne            | Signification                                                                                                                |
| ------------------ | ---------------------------------------------------------------------------------------------------------------------------- |
| Poste              |                                                                                                                              |
| (rôle)             | *Possédé*, *Titulaire* ou *Banc*.                                                                                            |
| Joueur, Club, Cote | Clic : sélection du joueur.                                                                                                  |
| Mise               | Mise conseillée ; entre parenthèses la probabilité de remporter le joueur avec cette mise (enchères observées sur MPGStats). Infobulle : courbe des chances de gagner (ordonnée) selon la mise (abscisse, à partir de la cote), avec la mise conseillée et la mise maximale. Courbe et probabilité affichée suivent la même formule, `(1 - r + r × F(b))^((N - 1) / N)` avec partage des égalités (voir encheres.md), et non les marchés simulés. |
| Max                | Mise maximale ; infobulle : prix de marché, perte (en crédits) s'il nous échappe, joueur de repli le plus souvent encore libre après le tour.                           |
| Note, Buts att.    | Comme dans Mercato.                                                                                                          |

---

## 5. Panneau « Joueur »

Détail du joueur sélectionné dans n'importe quel tableau (Mercato, Effectif, Préparation,
Live, Post mortem).

- **En-tête** : nom, club, poste, cote ; statut MPG (ou *Statut Betinf* quand Betinf complète un
  joueur disponible selon MPG, *Statut (dernier match)*, ou *Statut corrigé*), *Poste corrigé* le
  cas échéant ; ligne d'événement du dernier match de son club : *Sorti sur blessure J17 (73', date)*,
  *Carton rouge...*, *Second jaune (expulsé)...* ou *5e jaune de la saison...* (avec « suspendu au prochain
  match ») (« statut MPG / Betinf prime » si une liste lui donne déjà un statut) ; ligne
  *Betinf* si le joueur figure sur la liste du site : statut, blessure, marqueur, date de mise à
  jour, avec *MPG prime* (MPG donne déjà un statut) ou *a rejoué depuis, ignoré* (grisé) ;
  l'infobulle donne la date de la page et la légende des marqueurs ; *Déjà dans l'effectif*, *Acheté par un autre coach* ou *Dans l'effectif
  optimal* ; notes de l'évaluateur.
- **Synthèse** : note (barre), titularisation, buts attendus, note MPG, calendrier, fiabilité ;
  matchs exclus du calcul de titularisation (blessure, suspension ; saison précédente à part) ;
  *Statuts MPG cette saison / saison précédente* : nombre de journées où MPG le listait blessé,
  suspendu, incertain, absent, sur le nombre de listes lues (infobulle : statut journée par journée) ;
  mise min / cible / max,
  valeur estimée, prix de marché, commentaire.
- **Décomposition de la note** :
  - évaluateur « Points de match attendus » : une ligne par contribution (en points de match
    par journée, même unité pour tous les postes) ;
  - évaluateur « Critères pondérés » : tableau Critère / Valeur brute / Niveau (normalisé par
    poste) / Poids / Points (contribution à la note avant pénalité d'incertitude).
- **Statistiques** : saison en cours et précédente (matchs du club, joués, titulaire, buts,
  passes, note moyenne), puis les matchs (adversaire, titulaire / remplaçant / absent, note,
  buts). Si le chargement n'a pas récupéré la saison complète du joueur (seulement les derniers
  matchs du pool), elle est téléchargée en arrière-plan à la sélection (lecture publique, cache
  12 h) ; elle sert aussi au calcul suivant, qui n'est pas relancé automatiquement.
- **Calendrier de la période** : adversaires des journées couvertes par la ligue ; les
  journées sans adversaire connu sont comptées comme neutres.

### Corrections manuelles
Section **Corrections manuelles (n)** (ouverte d'office si le joueur en a). Elles servent à
corriger les données MPG (statut ou poste) quand MPG est en retard ou se trompe.

- Rappel du championnat, de la **journée de référence** et des valeurs MPG du joueur.
- **Tableau des corrections du joueur** : information (statut / poste), valeur, journées
  couvertes, case **Forcée**, état (*Appliquée*, *Ignorée : MPG dit …*, *Hors Jn*,
  *Remplacée par une plus récente* ; infobulle : date de saisie), bouton **Supprimer**.
- **Nouvelle correction** : Statut ou Poste, valeur, *de J* … *à J* (0 = jusqu'à nouvel ordre),
  *Forcée*, **Ajouter**.
  - *Non forcée* : la correction s'efface d'elle-même dès que MPG change d'avis sur ce joueur
    (vous êtes prévenu par un message orange).
  - *Forcée* : toujours appliquée.
- Les journées sont celles du championnat réel (Ligue Super : journées de la compétition).
- **Toutes les corrections du championnat** : liste cliquable (sélectionne le joueur).

Effet d'une correction : enregistrement immédiat, réapplication aux données, recalcul du
pipeline, nouveau calcul de la compo dans *Préparation du match*. Le post mortem signale
« Corrections modifiées depuis l'analyse » avec un bouton **Relancer l'analyse**.

---

## 6. Onglet « Préparation du match »

Disponible pour une vraie ligue ou un tournoi (pas pour une simulation). Prépare la compo et
le choix du bonus de la **prochaine journée** par simulation Monte Carlo (optimiseur de compo,
réglages dans *Paramètres > Composition*).

### 6.1 En-tête
Étape de la ligue ; journée MPG et journée réelle ; affiche (domicile / extérieur) ; nombre de
journées restantes ; règle d'égalité de buts MPG (équipe à domicile ou attaquant) ; bonus
disponibles et leur stock. Sans match à préparer : « La saison n'a pas commencé », « Saison
terminée » ou « Prochain match introuvable ».

### 6.2 Calcul
- Le calcul démarre automatiquement à la première ouverture de l'onglet après un chargement
  ou une correction manuelle. Après une modification des réglages, il faut cliquer
  **Calculer la compo**.
- *Calcul en cours…* et **Annuler** pendant le calcul.
- **Copier la compo** : copie la compo affichée dans l'onglet *Compo* (titulaires par poste
  avec capitaine, banc, remplacements tactiques, bonus) en texte, pour la reporter sur MPG.
- Nombre de simulations et durée ; avertissements de l'optimiseur en orange.

### 6.3 Recommandation
- **Compo recommandée** : formation, bonus (et sa cible) ou *sans bonus* ; points attendus
  (ou, en tournoi à élimination directe, probabilité de qualification = victoire + ½ nul),
  probabilités V / N / D et buts pour / contre.
- **Compo enregistrée sur MPG** : la même évaluation pour la compo actuellement enregistrée.
  Si elle utilise un bonus, comparaison *à bonus égal* (enregistrée sans bonus, recommandée
  sans bonus, recommandée avec ce bonus) : la recommandée peut garder le bonus pour plus tard.

**Infobulle des points attendus** (partout dans cet onglet) : courbe des matchs simulés.
Abscisse = écart de buts (une barre par écart), ordonnée = nombre de simulations. La moyenne,
la médiane et les centiles 20 % / 80 % portent sur la *note du match* = écart de buts + écart de
moyenne d'équipe / 4 (limité à ±0,45, pour départager deux matchs au même écart sans
l'inverser). Fond rouge : défaite, vert : victoire, entre les deux : nul ; les parts D / N / V
sont écrites en haut de chaque zone.

### 6.4 Onglets
- **Compo** : choix de la formation affichée (boutons radio ; la recommandée par défaut, les
  autres formations affinées), avec son évaluation sans bonus et l'écart avec la recommandée.
  Tableaux *Titulaires* et *Banc* :

  | Colonne       | Signification                                                           |
  | ------------- | ----------------------------------------------------------------------- |
  | Poste         | Poste du créneau (titulaires) ou du joueur (banc).                      |
  | Joueur        | « (vide : Rotaldo) » si créneau vide. Clic : sélection.                 |
  | Club, Affiche | Club et adversaire réel (vs = domicile, @ = extérieur).                 |
  | Statut        | Statut MPG s'il n'est pas disponible.                                   |
  | Joue          | Probabilité d'avoir une note (vert ≥ 75 %, orange ≥ 40 %, rouge sinon). |
  | Note att.     | Note MPG attendue s'il joue.                                            |
  | Buts att.     | Buts attendus (probabilité de jouer comprise).                          |
  | Rôle          | Capitaine, McDo+, Rempl. tactique.                                      |

  Puis la liste des **remplacements tactiques** (« X remplace Y si sa note est inférieure à … »).
  Si la ligue autorise les **remplacements live**, une seconde liste propose ceux à faire en mode live,
  à la place des tactiques, dans l'ordre des coups d'envoi (heure locale) : « Avant sam. 02/01 19h00 : X
  remplace Y s'il n'a pas joué, ou s'il a moins de 5.5 sans avoir marqué », avec la part des simulations où
  le remplacement est fait, la comparaison live / tactique pour cette compo et les titulaires incertains
  que personne ne peut remplacer. *Copier la compo* les inclut.
  La ligne **En live** du sélecteur montre, pour chaque formation, les meilleurs titulaires pour ce mode (la
  meilleure d'abord ; aussi en tableau dans l'onglet *Formations*) ; sous la recommandation, une ligne compare la meilleure à la compo recommandée en tactique (écart, marge d'erreur, titulaires qui changent).
- **Bonus** : évaluation sans bonus, bonus à garder pour les playoffs (ligues avec playoffs ; leur
  calcul prend une à deux minutes : en attendant, compo provisoire sans aucun conseil de bonus ; la liste
  *Bonus à garder* permet d'imposer une autre combinaison simulée, mémorisée pour la ligue et reprise par l'analyse de ligue), puis une ligne par bonus disponible : stock, cible,
  points attendus (infobulle : courbe), **Gain** (par rapport à sans bonus), **Gain requis**
  (ce que le bonus rapporterait en le gardant pour les matchs suivants, décoté, et au moins le
  gain minimum), V / N / D, gains estimés aux matchs suivants, verdict (*Recommandé*,
  *À garder pour plus tard*, commentaire). Le bonus conseillé est celui qui dépasse le plus son
  gain requis.
- **Formations** : chaque formation testée (points attendus avec courbe en infobulle,
  V / N / D, buts pour / contre). Les formations marquées `*` ont été affinées (échanges de
  joueurs, remplacements tactiques) : cliquer pour voir leur compo dans l'onglet *Compo*.
- **Effectif** : prévisions de tous vos joueurs (tableau triable, redimensionnable en hauteur) :
  poste, club, affiche (« ne joue pas »), statut, probabilité de jouer, note attendue
  (infobulle : distribution simulée de ses notes), buts attendus et **Impact** :
  - titulaire : points attendus perdus si on le remplaçait par la meilleure alternative ;
  - autre joueur : points gagnés / perdus en l'alignant à la place du titulaire le plus
    favorable (orange si positif : écart dans le bruit ou alternative non testée).

  Cliquer un joueur affiche **« Pourquoi X ? »** : verdict (titulaire, équivalent dans le bruit,
  remplaçant…), rôle dans les remplacements tactiques, détail de la probabilité de jouer
  (saison, saison précédente, derniers matchs, statut MPG, retour de blessure / suspension) et
  de la note attendue (moyenne lissée, buts, forme récente, score attendu du match réel et
  sensibilité de la note au score, effet domicile / extérieur).
- **Adversaire** : compo probable de l'adversaire (formation de son dernier match ou déduite de
  son effectif) et prévisions de son effectif.
- **Compo MPG actuelle** : la compo enregistrée sur MPG (titulaires, banc, remplacements).

---

## 6 bis. Fenêtre « Analyse de ligue »

Projection du reste de la saison pour tous les coachs de la ligue chargée (saison commencée, calendrier MPG connu ; pas en tournoi). Le calcul est fait par l’optimiseur de compo sélectionné, en arrière-plan. Il est relancé à chaque chargement et après chaque correction manuelle, à la première ouverture de la fenêtre, et à la demande avec **Calculer**. Rien n’est envoyé à MPG.

**Compos.** Pour chaque journée restante de la saison régulière, la **préparation de match complète** (le même calcul que l’onglet Préparation du match : formations, échanges, capitaine, remplacements tactiques, bonus) est lancée pour chaque coach contre son adversaire réel. Notre compo de la journée à préparer est donc exactement celle de la Préparation. Les journées s’enchaînent :
- le stock de bonus de chaque coach perd les bonus recommandés aux journées précédentes ;
- la compo précédente de l’adversaire (qui sert à prévoir la sienne) est celle calculée pour lui à la journée d’avant ;
- les statuts actuels (blessures, suspensions) valent jusqu’à la journée à préparer ; ensuite tous les joueurs sont supposés disponibles.

Les compos sont calculées en parallèle : chacune démarre dès que la compo précédente de son coach et celle de son adversaire sont prêtes, et chaque préparation simule elle-même ses scénarios sur plusieurs cœurs (environ une minute pour 8 coachs, 6 journées et 10 000 simulations sur 20 cœurs ; environ 15 s avec 2 000). Seul le choix de la compo est calculé : l'audit, les tests de robustesse et l'impact de chaque joueur, propres à l'onglet Préparation, sont sautés sans changer la compo. Une barre indique les étapes faites (compos, puis journées simulées).

**Simulation.** Des saisons complètes sont ensuite simulées avec ces compos, bonus compris : une seule série de prestations par journée, commune à tous les matchs. Les matchs déjà terminés comptent avec leur score officiel ; une journée en direct est simulée entièrement (les notes déjà tombées sont ignorées). Les scénarios viennent de la banque en RAM (lot titre). Le résultat ne dépend pas du nombre de threads.

**Réglages** : *Saisons simulées* (5 000 par défaut, 100 à 50 000) ; *Force (tous contre tous)*, décochée par défaut, qui ajoute pour chaque saison et chaque journée les matchs de chaque coach contre chacun des autres, avec les mêmes compos sans leur bonus.

**Onglets**

- **Classement** : classement actuel (points, matchs, V-N-D, différence), puis *Force* = points par match attendus contre chacun des autres coachs, à domicile et à l’extérieur, sans bonus (infobulle : buts marqués et encaissés par match) ; *Calendrier* = points par match attendus sur les matchs restants réels (bonus compris) ; points et différence attendus en fin de saison régulière ; rang moyen ; avec des playoffs, chance de se qualifier et d’être champion ; enfin la distribution du rang final (égalités départagées au hasard ; la colonne « 1er » donne la chance de finir premier). Notre équipe est en bleu.
- **Journées** : pour une journée, chaque affiche avec les buts attendus (moyenne simulée, buts MPG compris ; le score exact le plus fréquent est en infobulle) et les chances de victoire à domicile, de nul et de victoire à l’extérieur ; le score réel pour les matchs joués.
- **Compos** : pour une journée de saison régulière, la compo de chaque coach (ou d’un seul) : formation, adversaire, somme des notes attendues des titulaires (présence comprise), titulaires par ligne, capitaine, banc, remplacements tactiques et bonus. « (optimisée) » : préparation complète ; « (estimée) » : l’optimisation a échoué pour ce coach, compo heuristique et bonus tiré au hasard.
- **Hypothèses** : rappel des hypothèses du calcul, nombre de compos optimisées, usage du cache de scénarios.

Playoffs (affiches inconnues d’avance) : compos heuristiques ; les N premiers sont qualifiés (nombre fixé par la ligue), dans le tableau de MPG (premier contre dernier ; à 6, les deux premiers sont exemptés du barrage), chaque équipe utilise ses bonus restants du plus fort au plus faible (gain moyen mesuré ; une équipe exemptée garde le sien) et une égalité est tirée au sort.

**Bonus gardés pour les playoffs.** Au-dessus du classement : les bonus que notre équipe a intérêt à garder, avec leur effet sur le titre, les points et la qualification (infobulle : meilleure combinaison pour 0, 1, 2… bonus gardés). Nos compos sont calculées sans eux. Seule notre équipe garde des bonus dans le classement affiché : notre chance de titre y est donc plutôt optimiste. Le même choix sert à la préparation du match (calculé une fois par chargement ; « Calculer » le refait).

---

## 6 ter. Fenêtre « Championnats »

Menu *Affichage > Championnats*. Lecture seule, à partir des données chargées (aucun appel à MPG).

- **Championnat** : le championnat réel de la compétition ; en Ligue Super, un sélecteur par championnat d’origine des clubs.
- **Classement**, calculé depuis les matchs joués (3 points la victoire, 1 le nul ; départage par différence de buts, puis buts marqués) : points, matchs, V-N-D, buts pour et contre, différence, buts marqués et encaissés par match, points à domicile et à l’extérieur (infobulle : bilan), forme sur les 5 derniers matchs (infobulle : affiche et score).
- **Clic sur un club** (un second clic le referme) : son détail s’affiche sous le classement.
  - Rang, bilan, Elo ClubElo ; buts marqués et encaissés par match, à domicile et à l’extérieur ; saison précédente.
  - 6 derniers résultats et 6 prochains matchs, avec le rang de l’adversaire.
  - **Effectif** : tous les joueurs MPG du club, triables (clic sur l’en-tête, Maj+clic pour un tri secondaire) : poste, cote, statut (corrections manuelles comprises), coach MPG qui le possède dans la ligue (en bleu : nous), matchs joués / matchs du club, titularisations, minutes, note moyenne, buts (infobulle : penalties), buts par match, passes décisives, clean sheets, puis les prévisions de l’évaluateur : probabilité d’être titulaire et note attendue. *Saison précédente* affiche les statistiques de la saison passée. Un clic sur un joueur l’ouvre dans le panneau **Joueur**.

---

## 7. Onglet « Match en direct »

Suit les matchs MPG en direct de **toutes les ligues et tous les tournois du compte**,
indépendamment de la compétition chargée, recalculés par le moteur de match de WaterMPG à partir
des notes réelles.

- **Tableau des matchs en cours** (en haut) : une ligne par compétition dont la journée est en
  direct d'après le dashboard MPG (ligue en saison avec `isLive`, tournoi en cours avec `isLive`).
  Colonnes : compétition, journée, équipes (la nôtre en jaune), **score** (buts réels connus,
  CSC compris, puis entre parenthèses en bleu les buts MPG du calcul avec notes estimées ; score
  calculé une fois le match validé), chances de **victoire / nul / défaite** de notre équipe
  (prédiction ; 100 % sur le résultat une fois le match validé), état (À venir, En cours, Terminé,
  joueurs en attente de note, heure de la dernière mise à jour). Le premier match est sélectionné
  par défaut ; cliquer une ligne affiche le détail de ce match en dessous.
- **Données de chaque compétition** : chaque compétition en direct est chargée en arrière-plan
  comme un chargement normal (cache compris, corrections manuelles du championnat appliquées),
  une à la fois, le match sélectionné d'abord : elle fournit le match, le nom des équipes et les
  prévisions des joueurs. La compétition déjà chargée dans l'application reprend ses données sans
  requête (et les nouvelles données à chaque rechargement). Échec : *Chargement impossible*
  (infobulle : erreur), nouvel essai avec **Rafraîchir**.
- **Rafraîchir** : relit la liste des matchs (dashboard) et le détail de chaque match en cours
  (en arrière-plan). **Auto** : détail des matchs en cours toutes les *s* secondes (15 s minimum,
  60 s par défaut), liste des matchs toutes les 5 minutes. Le rafraîchissement automatique n'a
  lieu que si l'onglet est visible. Erreur réseau en rouge.
- **Score** (détail du match sélectionné) : journée, état (À venir, En cours, Terminé), score
  calculé ; match en cours avec prédiction : buts réels connus puis, en bleu entre parenthèses,
  buts MPG du calcul avec notes estimées (et leurs buteurs). *Score provisoire* tant
  que des joueurs n'ont pas de note. Comparaison avec le score affiché par MPG : en direct, MPG
  ne compte que les buts réels des titulaires ; une fois le match terminé, le score officiel est
  comparé au calcul (orange s'il diffère).
- **Prédiction** (match non terminé) : score attendu, dont buts MPG, probabilités de victoire /
  nul / défaite, scores les plus probables et buteurs MPG probables (≥ 5 %). Calculée pour chaque
  match en cours du tableau par
  l'optimiseur de compo sélectionné (Monte Carlo, `simulations` scénarios, même graine) après
  chaque mise à jour du match, en arrière-plan. Les prestations connues remplacent la prévision :
  - joueur sans note dont le match réel est terminé : n'a pas joué ;
  - note dans un match réel terminé : note et buts tels quels ;
  - note dans un match réel en cours : note provisoire et buts déjà marqués, plus des buts
    supplémentaires tirés selon `Poisson(buts attendus × part du match restante)` (minute
    affichée par MPG, moitié si inconnue), chacun valant `ratingPerGoal` de note, et un écart de
    note `residualDeviation × √(part restante)` ;
  - sans note, match réel en cours : entre en jeu avec la probabilité prévue × part restante ;
  - match réel à venir : note et buts tirés par le modèle de l'optimiseur (§3 de match.md).

  Remplacements, bonus, buts MPG : moteur de match. Les prévisions des joueurs (notes et buts
  attendus) et les scénarios tirés sont calculés **une seule fois** par match (premier affichage,
  ou rechargement des données) puis gardés : chaque mise à jour du direct ne fait que remplacer
  ce qui est connu dans ces mêmes scénarios. Prévisions tirées du jeu de données de la compétition
  du match (journée réelle du match).
- **Estimations dans les tables** (match non terminé), en bleu clair, pour chaque joueur dont la
  prestation n'est pas définitive (pas encore noté, ou match réel en cours) : *Note* = note réelle
  attendue s'il joue son match réel (la même dans les deux équipes, indépendante des compos),
  *Finale* = note finale moyenne quand il est dans la compo finale (bonus, capitaine, malus de
  poste ; un remplacement tactique l'en sort quand il est mauvais, d'où une moyenne plus haute),
  et pendant le match la note finale du calcul avec notes estimées (joueur absent de ce calcul,
  P(jouer) < 50 % : note finale estimée de l'entrant de sa case, marquée `*`, et *Info* « remplacé
  par X (estimé) » ; case dont le remplaçant n'a pas encore joué : l'entrant estimé, ou le
  Rotaldo, en bleu sur la ligne), colonne **P(but)**
  (au moins un but réel compté) et probabilité de but MPG dans *But MPG* ; infobulle : part des
  simulations où il joue, où il est dans la compo finale, où il sort en remplacement tactique,
  buts réels attendus. En-tête de chaque équipe :
  *Prévu* (buts attendus dont réels et MPG). Les estimations sont propres à chaque équipe (en
  tournoi un même joueur peut être dans les deux).
- **Une table par équipe** (côte à côte si la fenêtre est large) : en-tête avec formation,
  moyenne d'équipe, bonus effectif (*volé par Miroir*) ou *perdu* ; ligne de buts (réels, MPG,
  CSC concédés dont Rotaldos, buts adverses annulés par Arrêt MPG ou Valise).

  | Colonne | Signification                                                                                             |
  | ------- | --------------------------------------------------------------------------------------------------------- |
  | Poste   |                                                                                                           |
  | Joueur  | (C) = capitaine ; Rotaldo en rouge. Clic : sélection. Match en cours : infobulle *Issues du poste* (occupant de la compo finale dans les simulations, Rotaldo compris), s'il y en a plusieurs. |
  | Note    | Note MPG (« … » : pas encore notée) ; vert ≥ 7, orange < 5, rouge < 4.                                    |
  | Bonus   | Total des bonus ; infobulle : défense, capitaine, bonus joué, changement de poste.                        |
  | Finale  | Note après bonus.                                                                                         |
  | Buts    | Buts réels (et buts annulés).                                                                             |
  | But MPG | *BUT MPG*, *annulé*, ou lignes adverses franchies / à franchir.                                           |
  | Info    | Origine (remplaçant, remplacement tactique ou live, Rotaldo), joueur remplacé, minute de jeu si en cours. |
- **Déroulement** : événements du match (remplacements, buts MPG, bonus…). Match en cours avec
  prédiction : événements du même calcul que le score entre parenthèses (notes réelles et, pour
  les joueurs en attente, note estimée ; absent si P(jouer) < 50 %).
- **Matchs réels** : nombre de matchs réels de la journée terminés.

---

## 8. Panneau « Paramètres »

- **Recalcul automatique**, **Recalculer** (et durée du dernier calcul), dernière erreur du
  moteur.
- Un onglet par étape du pipeline, avec le choix du module s'il y en a plusieurs, sa
  description, **Valeurs par défaut** et ses paramètres :
  - **Évaluation** : *Points de match attendus* (défaut) ou *Critères pondérés* ;
  - **Cotation** : *Valeur au-dessus du remplaçant* ;
  - **Effectif** : *Formations simulées* (défaut : effectifs candidats départagés par simulation
    de matchs) ou *Sac à dos par poste + diversification* ;
  - **Composition** : *Simulation Monte Carlo* (optimiseur de compo : préparation du match,
    formations simulées de l'effectif, post mortem).
- Édition des paramètres : groupes repliables ; certains groupes sont présentés en tableau
  (ligne × colonne). Survoler un paramètre affiche son explication et sa valeur par défaut.
  **Ctrl+clic** pour saisir une valeur au clavier, **double clic droit** pour revenir à la
  valeur par défaut. La valeur est prise en compte en fin de saisie (relâchement du curseur).
- **Fichier** : chemin de `settings.json`, **Recharger le fichier**, **Tout remettre par défaut**
  (avec confirmation), chemin du cache.

Une modification est sauvegardée immédiatement et relance le pipeline mercato (si recalcul
automatique). La compo de *Préparation du match* n'est pas recalculée automatiquement
(bouton *Calculer la compo*) ; le post mortem utilise les réglages de compo au moment où son
analyse démarre.

---

## 9. Post mortem

Analyse a posteriori des journées terminées : qu'aurait donné une autre compo ? Lecture seule.
Les quatre fenêtres partagent la même compétition et la même journée sélectionnée. Elles
s'ouvrent au chargement d'une vraie ligue / d'un vrai tournoi, et peuvent être rouvertes depuis
le menu **Affichage**.

Chargement et analyse tournent en arrière-plan ; les journées apparaissent au fur et à mesure
(les plus récentes d'abord). L'analyse se fait en deux temps :
1. compo réelle rejouée et compos optimales de chaque formation (rapide) ;
2. si *Comparer à l'optimiseur de compo* est coché : compo que l'optimiseur aurait recommandée
   la veille de chaque journée (lent la première fois : chargement du détail de tous les joueurs
   du championnat et de l'historique ClubElo, puis cache). Plusieurs journées sont calculées à la
   fois, sur tous les cœurs : elles peuvent s'afficher dans le désordre.

**Espérance et chance.** Quand l'optimiseur a été calculé pour la journée, la compo réelle, celle de
l'optimiseur et les compos optimales sont aussi évaluées avec ce qu'on savait la veille, sur les
mêmes matchs simulés contre l'adversaire réel :
- *espérance* = points attendus avant le match : elle juge la **décision** ;
- *chance* = points obtenus − espérance : positive si le match a rapporté plus que prévu.

La compo réelle est évaluée telle qu'alignée : titulaires d'origine (avant remplacements), banc,
remplacements tactiques, capitaine et bonus. Une compo optimale n'a pas de banc : l'optimiseur lui
ajoute le sien et ses remplacements tactiques. Comme elle est choisie en connaissant les notes, son
espérance est souvent inférieure à celle de l'optimiseur. « - » : espérance non calculée.

### 9.1 Fenêtre « Post mortem »
- **Source** : saisir un *code ligue* (ex. `URXNFKHM`, ou un identifiant `mpg_league_…` /
  `mpg_division_…` / `mpg_tournament_…`) puis **Charger** ou Entrée ; ou **Compétition chargée**
  pour analyser la compétition ouverte dans l'application. Barre de progression et **Annuler**
  pendant le chargement ; erreur en rouge.
  Votre équipe est reconnue d'après vos compétitions MPG ; sinon choisir l'équipe à analyser.
- **Équipe analysée** : n'importe quelle équipe de la compétition (« (vous) » = la vôtre) ;
  changer d'équipe recharge l'analyse.
- Options (relancent l'analyse) :
  - *Compos optimales avec le bonus joué* : les compos optimales gardent le bonus réellement
    utilisé (McDo+ re-ciblé sur le meilleur titulaire) ; décoché : sans bonus.
  - *Comparer à l'optimiseur de compo* : voir ci-dessus. Données, effectifs de l'époque ;
    seul bonus disponible : celui réellement joué ; compo rejouée avec les notes réelles (banc et
    remplacements compris).
  - *Statuts MPG de l'époque* : l'optimiseur tient compte des blessures / suspensions / absences
    publiées par MPG pour chaque journée (listes parfois incomplètes : compléter avec des
    corrections manuelles) ; décoché : tous disponibles. Les corrections manuelles s'appliquent
    dans les deux cas.
- *Corrections modifiées depuis l'analyse* + **Relancer l'analyse** si des corrections ont été
  modifiées entre-temps.
- **Tableau des journées** (la plus récente en haut ; clic = sélection de la journée) :

  | Colonne                        | Signification                                                                                                                                                                                            |
  | ------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
  | Journée / Réelle               | Journée MPG et journée du championnat réel.                                                                                                                                                              |
  | Adversaire                     | « pas de match » si l'équipe n'a pas joué.                                                                                                                                                               |
  | Score, Pts, Moyenne            | Score recalculé de la compo réelle, points (3/1/0, coloré), moyenne d'équipe.                                                                                                                            |
  | Optimiseur, Pts optim.         | Compo de l'optimiseur : formation, score, moyenne, points ; infobulle : prévision de l'optimiseur la veille (courbe des matchs simulés, résultat réel marqué en rouge, part des simulations en dessous). |
  | Meilleure compo, Pts possibles | Meilleure compo optimale a posteriori.                                                                                                                                                                   |
  | Esp., Esp. optim., Esp. meilleure | Espérance avant match de la compo réelle, de celle de l'optimiseur et de la meilleure a posteriori (vides sans calcul de l'optimiseur). Infobulle : % V / N / D, buts attendus, points obtenus et chance. |

- **Avertissements** (données incomplètes).
- **Détail de la journée sélectionnée** sous le tableau : compo réelle, compo optimale et compo
  de l'optimiseur (côte à côte si la place le permet), chacune avec score, explications et les
  tables d'équipes du match rejoué (mêmes colonnes que *Match en direct*). La ligne *Espérance avant
  match* donne les points attendus, les % V / N / D et la chance ; infobulle : courbe des matchs
  simulés, résultat réel marqué en rouge. Pour la compo de
  l'optimiseur : prévision, joueurs qu'il considérait indisponibles, et ce qu'ont donné ses
  **remplacements tactiques prévus** (effectué, non déclenché, titulaire sans note, remplaçant
  sans note, remplaçant déjà entré…).

### 9.2 Fenêtre « Post mortem - Match »
Détail d'un match passé pour la journée sélectionnée. Combo **Compo** : compo réelle, compo de
l'optimiseur ou une compo optimale par formation. Affiche le score rejoué (et le score MPG
officiel pour la compo réelle), les explications et les deux équipes avec leur déroulement.
Les compos optimales sont rejouées avec les notes réelles contre la compo finale de
l'adversaire ; « Rotaldo(s) » signale une formation sans assez de joueurs notés à un poste.

### 9.3 Fenêtre « Post mortem - Compos optimales »
Pour la journée sélectionnée :
- résumé optimiseur / optimal / compo réelle ; ligne *Avant match* : espérance de chacune, et
  *décision* = espérance de l'optimiseur − espérance de la compo réelle ;
- **tableau des compos** : compo réelle, compo de l'optimiseur, meilleure compo de chaque
  formation (`*` = la meilleure, *(Rotaldo)* si incomplète) avec score, différence de buts,
  moyenne, points, **Espérance**, **Chance** et titulaires ((C) capitaine, (+1) cible du McDo+). La compo optimale est celle
  qui maximise la différence de buts contre l'adversaire réel, puis la moyenne d'équipe. Clic :
  détail dans *Post mortem - Match* ;
- **contre chaque coach de la journée** : chaque compo jouée contre la compo finale de chaque
  coach (même côté du terrain que le vrai match ; `*` = adversaire réel ; couleur = points),
  points moyens et bilan V / N / D.

### 9.4 Fenêtre « Post mortem - Statistiques »
Bilan sur toutes les journées analysées.
- *Comparer à tous les coachs de chaque journée* : chaque compo est jouée contre la compo finale
  de chaque coach (moyenne par journée) ; décoché : seulement contre l'adversaire réel.
- Résumé : sur les journées où l'optimiseur a été calculé, points de l'optimiseur, de la compo
  réelle et de l'optimal a posteriori (et pourcentage de l'optimal), écart à l'optimal par match.
- *Avant match* : espérance moyenne par match des trois compos, *décision* (positive : l'optimiseur
  avait la meilleure compo sur le papier) et *chance* de l'optimiseur et de la compo réelle. Toujours
  contre l'adversaire réel, et seulement sur les journées où les trois espérances sont connues.
- Tableau : compo réelle, compo de l'optimiseur, meilleure formation a posteriori (choisie
  journée par journée), puis chaque formation fixe (`*` = formation fixe qui aurait rapporté le
  plus). Colonnes : journées, points par match, total, % V / N / D, buts pour / contre par match,
  différence, moyenne d'équipe.
- **Points par journée** (repliable) : points de chaque compo à chaque journée.

---

## 10. Persistance et emplacement des données

Toutes les données sont dans le dossier **`WaterMPGData`**, à côté de l'exécutable :

| Fichier / dossier                   | Contenu                                                                                                                                                                                   |
| ----------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `token.txt`                         | Token MPG mémorisé (en clair). Supprimer pour forcer une nouvelle saisie.                                                                                                                 |
| `settings.json`                     | Paramètres de tous les modules (évaluation, cotation, effectif, composition) et module sélectionné. Sauvegardé à chaque modification ; rechargeable depuis le menu ou l'onglet *Fichier*. |
| `playoff_bonuses.json`              | Bonus à garder pour les playoffs choisis à la main, par équipe (absent : choix du calcul). |
| `corrections/championnat_<id>.json` | Corrections manuelles par championnat.                                                                                                                                                    |
| `cache/`                            | Réponses brutes de l'API MPG et des sources de statistiques (accélère les rechargements, consultable pour diagnostic). *Forcer le rafraîchissement* l'ignore au prochain chargement.      |
| `window.ini`                        | Position, écran et état maximisé de la fenêtre principale.                                                                                                                                |

La disposition des panneaux ImGui est enregistrée dans `imgui.ini` (dossier de travail de
l'application). Ne sont **pas** conservés d'une session à l'autre : la compétition chargée, les
filtres du mercato, le contexte de ligue modifié, l'onglet sélectionné des fenêtres.
