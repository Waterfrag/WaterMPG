# WaterMPG — Couche données : documentation fonctionnelle

[Ajouts du 17 décembre 2026 — simulation, validation et post mortem](decision.md)

Ce document décrit comment WaterMPG obtient ses données : les sources (API MPG, MPGStats, ClubElo, Betinf), le cache disque, les fichiers locaux (token, corrections manuelles), la séquence de chargement d'une compétition, les règles métier appliquées pendant la lecture, les structures de données produites et toutes les options qui influencent le chargement.

Code concerné : `WMPGClient`, `WMPGCache`, `WMPGDataProvider` / `WMPGApiDataProvider`, `WMPGStatsSource`, `WMPGClubEloSource`, `WMPGBetinfSource`, `WMPGMatchParser`, `WMPGCorrections`, `WMPGJsonWriter`, `WMPGLoadTask`, `WMPGAppState`, `WMPGCompetition`, `WMPGMatchDay`.

---

## 1. Place dans le pipeline

```
 Dashboard (WMPGClient::GetDashboard / GetPublicTournaments / simulation)
        |   WMPGCompetition choisie
        v
 WMPGAppState::StartLoad  --->  WMPGLoadTask (thread de chargement)
                                   |
                                   v
                          WMPGApiDataProvider::Load
                           |-- API MPG (WMPGClient + WMPGCache)
                           |-- MPGStats (WMPGStatsSource)    -> enchères observées
                           |-- ClubElo (WMPGClubEloSource)   -> force a priori des clubs
                           |-- Betinf (WMPGBetinfSource)     -> blessures et suspensions (complément des statuts MPG)
                           v
                    WMPGMercatoDataSet (+ WMPGMatchDay, + règles de tournoi)
                                   |
 WMPGAppState::Update (thread UI)  v
        |-- corrections manuelles (WMPGCorrections)
        v
 WMPGMercatoEngine (évaluation, cotation, optimisation d'effectif / de compo)
```

La collecte est isolée derrière l'interface `WMPGDataProvider` : le reste du pipeline ne connaît que le jeu de données neutre `WMPGMercatoDataSet` et ignore d'où il vient. L'unique implémentation est `WMPGApiDataProvider`.

---

## 2. Sources de données

### 2.1 API MPG (api.mpg.football)

API non officielle, celle de l'application web MPG. Les formats ne sont pas documentés : ils ont été relevés en décembre 2026, et la lecture est volontairement tolérante (champs absents, nombres transmis en chaînes, formes alternatives).

**Requêtes.** `WMPGClient` exécute de simples GET (libcurl via `Water::WUcURL`) avec les en-têtes de l'application web :

| En-tête           | Valeur                                                         |
| ----------------- | -------------------------------------------------------------- |
| `Accept`          | `application/json`                                             |
| `application`     | `mpg`                                                          |
| `client-language` | `fr-FR`                                                        |
| `client-version`  | `13.7.0` (à mettre à jour si MPG rejette une ancienne version) |
| `platform`        | `web`                                                          |
| `Authorization`   | `Bearer <token>` (routes authentifiées seulement)              |

- Données publiques (sans token) : `https://api.mpg.football/api/data{chemin}`.
- Données authentifiées : `https://api.mpg.football{chemin}`.
- Une erreur réseau, un code HTTP hors 2xx ou un JSON invalide lève une exception (récupérée par l'appelant).
- L'application ne fait **que des lectures** : aucune compo n'est jamais envoyée à MPG.

**Token.** Le token est celui du compte MPG de l'utilisateur (copié depuis le navigateur). `WMPGClient::SetToken` tolère un collage brut : le préfixe `Bearer`, les espaces, retours à la ligne et guillemets sont retirés. À la connexion, le dashboard est chargé de façon synchrone pour tester le token ; il n'est mémorisé (fichier `token.txt`, en clair) qu'en cas de succès.

**Endpoints utilisés** (A = authentifié, P = public ; durée = validité du cache, voir 2.4) :

| Endpoint                                                                                 | Accès | Cache                                                            | Usage                                                                     |
| ---------------------------------------------------------------------------------------- | ----- | ---------------------------------------------------------------- | ------------------------------------------------------------------------- |
| `/dashboard`                                                                             | A     | aucun                                                            | Ligues et tournois de l'utilisateur (tuiles `league` / `tournament`)      |
| `/contest/first-public-contests`, `/contest/mixed-public-contests?offset=N`              | A     | aucun                                                            | Tournois publics ouverts (20 pages au plus, 10 s par requête)                               |
| `/division/{divisionId}`                                                                 | A     | toujours relu                                                    | Règles de la ligue, équipes, état de la saison                            |
| `/tournament/{id}`                                                                       | A     | toujours relu                                                    | Règles du tournoi                                                         |
| `/championships/active`                                                                  | P     | 1 jour                                                           | Saison en cours et nombre de journées du championnat                      |
| `/rules`                                                                                 | A     | 7 jours                                                          | Effectif minimal par poste                                                |
| `/team/{teamId}`                                                                         | A     | toujours relu                                                    | Budget, effectif, bonus restants de chaque coach                          |
| `/teams/division/{d}` | A | toujours relu (mercato, ou secours) | Effectif et budget restant de chaque équipe pendant le mercato |
| `/division/{d}/available-players` | A | toujours relu (mercato) | Joueurs encore libres de la ligue |
| `/championship-clubs`                                                                    | P     | 7 jours                                                          | Noms des clubs                                                            |
| `/championship-players-pool/{championnat}`                                               | P     | 6 h                                                              | Pool de joueurs de la saison (**indispensable**)                          |
| `/championship-players-pool/{championnat}?season=N-1`                                    | P     | 30 jours                                                         | Saison précédente                                                         |
| `/championship-calendar/{championnat}?season=S`                                          | A     | 6 h                                                              | Calendrier ; numérotation des journées de la Ligue Super                  |
| `/championship-player-stats/{joueur}/{saison}`                                           | P     | 12 h ; saison N-1 : sans limite                                                             | Détail match par match d'un joueur |
| `/championship-matches/{championnat}/season/{S}/game-week/{n}`                           | A     | 30 jours (journées passées), 6 h sinon                           | Résultats et affiches journée par journée                                 |
| `/championship-players-statuses/{championnat}/season/{S}/game-week/{n}`                  | A     | 1 h                                                              | Blessures, suspensions… (journée à venir et précédente)                   |
| `/championship-players-statuses/{championnat}/current-game-week/matches`                 | A     | 1 h                                                              | Repli si la liste précédente est vide                                     |
| `/tournament/{id}/available-players`                                                     | A     | 30 min                                                           | Joueurs éligibles d'un tournoi (**indispensable** pour un tournoi)        |
| `/division/{d}/game-week/{n}/matches`                                                    | A     | 12 h (calendrier), toujours relu (journée en cours / à préparer) | Matchs entre coachs d'une journée                                         |
| `/division-match/{id}`                                                                   | A     | toujours relu                                                    | Détail d'un match en cours (notes en direct, avancement des matchs réels) |
| `/division/{d}/match/{m}/team/{t}/match-team-formation`                                  | A     | toujours relu                                                    | Compo enregistrée et bonus restants                                       |
| `/match-team-formations/division-match/{id}/previous-formations-by-teams`                | A     | toujours relu                                                    | Compo d'origine de l'adversaire à la journée précédente                   |
| `/tournament/{id}/team`, `/tournament/{id}/coach`, `/tournament/{id}/round/{r}/my-match` | A     | toujours relu                                                    | Match du tour en cours d'un tournoi rejoint                               |
| `/tournament-match/{id}`                                                                 | A     | toujours relu                                                    | Détail d'un match de tournoi en cours                                     |
| `/tournament/{id}/match/{m}/team/{t}/match-team-formation`                               | A     | toujours relu                                                    | Compo enregistrée pour le match de tournoi                                |

**Énumérations MPG utilisées.**

- Poste (`position`) : 1 gardien, 2 défenseur, 3 milieu, 4 attaquant. Poste fin (`ultraPosition`) : 10 G, 20 DC, 21 DL, 30 MD, 31 MO, 40 A.
- État d'une ligue (`divisionStatus`) : 1 création, 3 mercato, 4 saison en cours, 5 terminée ; `isLive` : journée en cours.
- Statut d'un joueur pour une journée (`playerStatuses`) : 1 incertain, 2 blessé, 3 suspendu, 4 match reporté, 5 match avancé, 6 absent (sélection, raison personnelle). 4 et 5 sont traités comme « disponible ».
- Prestation sur un match réel (`playerPerformances`) : 1 titulaire, 2 entré en jeu, 4 blessé, 5 suspendu, 6 hors du groupe.
- Match entre coachs : 0 à venir, 1 en cours (ou terminé non validé), 2 validé (compo finale, remplacements appliqués).
- Bonus (nom API → bonus) : `removeGoal` (Valise), `boostOnePlayer` (McDo+), `nerfGoalkeeper` (Suarez), `boostAllPlayers` (Zahia), `mirror` (Miroir), `blockTacticalSubs` (Tonton Pat'), `fourStrikers` (4-2-4), `nerfAllPlayers` (Cheat Code).
- Identifiant de joueur : `mpg_championship_player_<n>`. Championnats : 1 Ligue 1, 2 Premier League, 3 Liga, 4 Ligue 2, 5 Serie A, 6 Ligue des champions, 7 Ligue Super.

### 2.2 MPGStats (mpgstats.fr)

Site communautaire gratuit qui agrège les enchères observées dans les ligues MPG. Utilisé **uniquement pour les ligues** (pas pour les tournois, à prix fixes).

- `https://backend.mpgstats.fr/leagues/summary.json` : liste des championnats (`id` = identifiant MPG, `cleanName`, ex. 4 → `Ligue-2`). Cache 7 jours, clé `mpgstats_leagues`.
- `https://api.mpgstats.fr/leagues/{cleanName}.json` (~1,5 Mo) : un fichier par championnat. Cache 24 h, clé `mpgstats_league_<id>` : le site n'est sollicité qu'une fois par jour au plus.

Dans le tableau `p`, chaque joueur porte `k` (numéro MPG : `mpg_championship_player_<k>`) et un bloc `a` (période par défaut, prix payé **au premier tour**) :

| Clé                 | Signification                                                  |
| ------------------- | -------------------------------------------------------------- |
| `n`                 | ventes observées                                               |
| `BR1`, `BR2`, `BR3` | part des ligues (en %) où le joueur est acheté au tour 1, 2, 3 |
| `m`, `M`            | prix minimum, maximum                                          |
| `D1a`, `D9a`        | 1er et 9e déciles                                              |
| `Q1a`, `Q2a`, `Q3a` | quartiles (Q2 = médiane)                                       |

Les mêmes clés suffixées `6`, `8`, `10` (`n8`, `BR18`, `Q28`, `D98`, `M8`…) donnent l'échantillon des ligues de 6, 8 ou 10 coachs (pas de `D1` par taille). Le résultat est rangé dans `WMPGPlayerProfile::auctionMarket` (index 0 : toutes tailles, 1/2/3 : 6/8/10 coachs). Un échantillon de moins de 3 quantiles exploitables est vidé ; un joueur dont l'échantillon toutes tailles est vide n'a pas de marché. Ces données alimentent le prix de marché et la probabilité de remporter une enchère (voir la documentation du mercato).

Si le fichier est inaccessible (et absent du cache), un avertissement est émis et le prix de marché retombe sur l'estimation générique.

**Prix récents** (`WMPGAttachRecentAuctions`). Les prix montent au fil des semaines et la période par défaut est en retard. Tant que la ligue n'est pas en saison, les 60 joueurs libres les plus disputés (taux d'achat × prix médian) sont relus sur `https://backend.mpgstats.fr/player/auctions/{i}.json` (`i` : numéro MPGStats, dans le fichier du championnat), période `short`.

- Au plus 60 téléchargements par 24 h et par championnat, toutes ligues confondues (clé `mpgstats_recent_quota_<id>`), espacés de 0,3 s, arrêtés après 3 échecs de suite. « Forcer le rafraîchissement » ne les relit pas.
- Cache 24 h, clé `mpgstats_recent_<id>_<i>`, réduit aux lignes utiles. En cas d'échec, il sert encore 7 jours ; sinon le joueur garde ses prix habituels et un avertissement est émis.
- Par taille de ligue, la courbe récente remplace l'ancienne, lissée par l'équivalent de 10 ligues de l'ancienne (`WMPGBlendRecentSample`).
- Jamais utilisés dans les backtests, qui rejouent des dates passées.

### 2.3 ClubElo (clubelo.com)

Site bénévole qui publie un classement Elo de ~1 700 clubs européens, calculé uniquement sur les résultats et comparable entre pays et divisions. Il sert d'**a priori à la force des clubs** (en backtest, il prédit nettement mieux que les résultats lissés de la saison).

- Classement à une date : API CSV `http://api.clubelo.com/AAAA-MM-JJ` (colonnes `Rank,Club,Country,Level,Elo,From,To`, délai de connexion 5 s), sinon la page `http://clubelo.com/AAAA-MM-JJ` lue en HTML (10 s), sinon le cache même périmé. Une réponse de moins de 200 clubs est considérée comme invalide.
- Cache : clé `clubelo_AAAA-MM-JJ`, format texte `nom;pays;elo` par ligne. Le classement du jour est gardé 24 h ; ceux des dates passées ne sont **jamais** retéléchargés.
- Dates chargées : aujourd'hui ; avec l'option `clubEloHistory` (post mortem, backtests), aussi la veille du premier match de chaque journée jouée. Une pause d'une seconde sépare deux téléchargements.
- Résultat : `WMPGClubProfile::eloHistory`, liste (date, Elo) croissante ; `CurrentElo()` = dernière valeur.

**Rapprochement des noms MPG → ClubElo** (`Match`), par étapes, chaque étape n'acceptant qu'une correspondance unique :
1. table d'alias pour les noms trop différents (Paris → Paris SG, Inter → Internazionale, Bayern → Bayern München, Nottingham Forest → Forest, Bruges → Brugge, Salzbourg → RB Salzburg, Copenhague → FC Kobenhavn, Étoile Rouge → Crvena Zvezda, etc.) ;
2. nom exact (nom long puis nom court), dans le pays du championnat ;
3. nom normalisé : minuscules, sans accents ni ponctuation, sans les sigles juridiques (FC, AC, SC, AFC, FK, SK, SV, SSC, CD, UD, SD, CF, Club, The) ;
4. championnat national uniquement : tous les mots de l'un contenus dans l'autre (Hull City / Hull).

Pays par championnat : 1 et 4 → FRA, 2 → ENG, 3 → ESP, 5 → ITA. En Ligue Super, le pays est celui du championnat réel du club ; en Ligue des champions, aucun filtre de pays. Les clubs non reconnus sont listés dans un avertissement (ils sont supposés de niveau moyen, puis corrigés par leurs résultats).

`WMPGTruncateClubElo(dataSet, journée)` retire, pour un backtest, toutes les notes datées du jour du premier match de la journée ou après (aucune information future).

### 2.3 bis Betinf (betinf.com)

Liste des blessés et suspendus par championnat, maintenue par le site (mise à jour environ une fois par jour). Sert à compléter les statuts MPG, souvent partiels en début de semaine (voir 4.4). Code : `WMPGBetinfSource`.

- Pages HTML statiques : `https://www.betinf.com/{france|england|spain|italy}_injured.htm` (championnats MPG 1, 2, 3, 5). **Pas de page Ligue 2** ni Ligue des champions : rien n'est chargé pour ces championnats. En Ligue Super, une page par championnat réel des clubs.
- Structure : un `<h3>` par club suivi d'un tableau, une ligne par joueur : date de mise à jour de l'entrée (`JJ.MM`, l'année est déduite de la date de la page « Last updated JJ.MM.AAAA HH:MM GMT »), « Prénom Nom (poste) » sans accents, matchs joués, buts-passes, blessure (texte libre en anglais), marqueur.
- Marqueur → statut : `s` suspendu ; `?` incertain ; `?-` (peu probable), `-` (forfait) ou aucun marqueur avec une blessure → blessé ; ni marqueur ni blessure → absent ; `?+` (probable) → disponible (affiché seulement).
- Cache : clé `betinf_<page>` (HTML brut). Une page est **relue quand sa copie a plus de 6 h** (`WMPG_BETINF_MAX_AGE_SECONDS`), ou à chaque chargement avec « Forcer le rafraîchissement ». En cas d'échec, la copie périmée sert de secours (avertissement).
- Politesse : le `robots.txt` du site demande 60 s entre deux requêtes. Une page qui viendrait moins de 60 s après la précédente n'est pas demandée : la copie périmée est utilisée et la page est relue à un chargement suivant (avertissement « reporté »). En pratique, le premier chargement d'une Ligue Super ne lit qu'une page sur quatre.
- Option `externalStatuses` de `WMPGLoadOptions` (vrai par défaut) : coupée pour le post mortem et les backtests, car Betinf ne donne que l'état actuel.

**Rapprochement des clubs** : alias (Betinf « Paris » = Paris FC, « PSG » = Paris ; Manchester City / United → Man. City / United ; Deportivo La Coruna → La Corogne ; Racing Santander → Santander ; « Ossasuna », coquille du site → Osasuna), puis nom normalisé identique (même normalisation que ClubElo), puis seul club dont les mots contiennent ceux de l'autre (Rayo / Rayo Vallecano). Club non reconnu : avertissement, ses joueurs sont cherchés par nom complet dans tout le championnat.

**Rapprochement des joueurs**, dans le club, chaque règle devant désigner un seul joueur : nom complet normalisé ; nom MPG seul (joueurs à un nom) ; nom MPG en fin du nom Betinf avec la même initiale de prénom ; nom MPG contenu dans le nom Betinf ; surnom Betinf égal au prénom MPG (Juanlu, Kike). Sinon, nom complet dans tout le championnat (transfert). Les entrées non rapprochées sont listées dans un avertissement (souvent des joueurs absents du pool MPG). Constaté le 2026-12-20 : 347 entrées rapprochées sur 354 en Ligue Super.

### 2.4 Cache disque

**Emplacement.** Toutes les données locales sont dans `WaterMPGData`, **à côté de l'exécutable** (ex. `x64/Release/WaterMPGData`), créé au besoin :

| Chemin                                           | Contenu                                                     |
| ------------------------------------------------ | ----------------------------------------------------------- |
| `WaterMPGData/cache/`                            | Réponses brutes de l'API MPG, de MPGStats, de ClubElo et de Betinf |
| `WaterMPGData/token.txt`                         | Token MPG (en clair, à ne pas partager)                     |
| `WaterMPGData/settings.json`                     | Paramètres des modules (évaluation, cotation, optimisation) |
| `WaterMPGData/corrections/championnat_<id>.json` | Corrections manuelles                                       |

**Fichiers.** Un fichier `<clé>.json` par ressource. La clé est `public` ou `auth` suivie du chemin de l'endpoint ; tout caractère hors `[A-Za-z0-9-_]` devient `_` (ex. `/championship-players-pool/1?season=2025` → `public_championship-players-pool_1_season_2025.json`). L'écriture est atomique (fichier temporaire puis renommage). Le cache n'est jamais purgé automatiquement : il sert aussi d'historique et permet d'inspecter les réponses brutes.

**Règle de lecture (`Fetch`)** pour chaque ressource :
1. sauf rafraîchissement forcé, le cache s'il a moins que la durée de validité de la ressource (date de dernière écriture du fichier) ;
2. sinon l'API ; la réponse est mise en cache ;
3. si l'appel échoue, le cache **périmé** (avertissement « Données en cache (périmées) utilisées pour … ») ;
4. sinon : exception si la ressource est indispensable, avertissement sinon.

Les ressources « toujours relues » (effectifs, compos, matchs en direct) ont une validité nulle : le cache ne sert qu'en secours si le réseau échoue. Le cache n'est pas cloisonné par compte : changer de token réutilise les ressources authentifiées encore valides (règles, calendrier…), qui ne dépendent pas du compte.

### 2.5 Corrections manuelles

Les données MPG brutes restent dans le cache ; les corrections de l'utilisateur sont gardées à part, par championnat, dans `WaterMPGData/corrections/championnat_<id>.json`, et réappliquées après chaque chargement.

- **Objet** : le statut (disponible, incertain, blessé, suspendu, absent) ou le poste (G, D, M, A) d'un joueur.
- **Plage** : de la journée `from` à la journée `to` du championnat (0 = jusqu'à nouvel ordre). En Ligue Super, ce sont les journées de la Ligue Super.
- **Journée considérée** : la journée réelle du match à préparer, sinon le début de la période du mercato (`WMPGCorrectionGameweek`).
- **Priorité** : pour un joueur et une information, la correction la plus récente qui s'applique l'emporte.
- **Contradiction** : à la saisie, la valeur MPG du moment est mémorisée (`source`). Une correction **non forcée** est ignorée (« contredite ») si MPG donne aujourd'hui une troisième valeur, différente de celle de la saisie et de la correction ; un message l'explique. Une correction **forcée** s'applique toujours.
- **Réversibilité** : les valeurs MPG d'origine sont gardées (`mpgAvailability`, `mpgPosition`) ; chaque application repart d'elles.
- Saisie dans le panneau Joueur ; aussi utilisées par le post mortem pour chaque journée analysée.

Format du fichier :

```json
{
  "championshipId": 4,
  "corrections": [
    {
      "playerId": "mpg_championship_player_123456",
      "playerName": "Dupont",
      "kind": "statut",            // "statut" ou "poste"
      "value": 2,                  // statut : 0 dispo, 1 incertain, 2 blessé, 3 suspendu, 4 absent ; poste : 0 G, 1 D, 2 M, 3 A
      "valueName": "Blesse",       // lisible, ignoré à la lecture
      "from": 15, "to": 0,
      "forced": false,
      "source": 0,                 // valeur MPG à la saisie, -1 inconnue
      "createdAt": "2026-12-16 10:42"
    }
  ]
}
```

Une entrée dont la valeur sort de l'énumération (fichier modifié à la main) est ignorée. Un fichier illisible donne un jeu vide.

---

## 3. Séquence de chargement d'une compétition

Le chargement tourne sur un thread dédié (`WMPGLoadTask`) ; l'interface affiche l'étape et l'avancement, et peut l'annuler (bouton). Entre parenthèses : l'avancement affiché.

1. **Compétition MPG** (2 %) — ligue : `/division/{id}` ; tournoi : `/tournament/{id}` ; simulation de tournoi : réglages fabriqués sans requête (budget et limite par club choisis, 128 coachs). Lus : championnat, budget, mode, aller simple, playoffs, tour de mercato, équipes des coachs, `liveState` (première journée réelle, nombre de journées avec et sans playoffs, journée en cours). Sans championnat connu : Ligue 1 par défaut (avertissement).
2. **Championnat** (8 %) — saison et nombre de journées (`/championships/active`). Par défaut : saison d'après la date (une saison AAAA commence en juillet AAAA), 38 journées.
3. **Règles** — effectif minimal par poste (`/rules`, avec token).
4. **Équipes** (12 %) — `/team/{id}` de chaque coach : notre effectif (prix payés) et budget restant, les joueurs déjà pris par les autres, les bonus restants. Pendant un tour de mercato, notre équipe porte aussi `bids` (`[{ id, price, bidDate }]`, nos offres envoyées) et `availableBudget` = budget − offres en cours : le budget restant du calcul réintègre ces offres, qui ne sont pas encore payées. Les équipes adverses ne sont pas lisibles par `/team/{id}` pendant le mercato (403 « divisionIsNotLive », ou 500 tant qu'elles ne sont pas créées ; `usersTeams` ne donne alors que leur numéro). Pendant le mercato (statut de division 3), leur effectif (joueurs remportés aux tours précédents) et leur budget restant viennent donc de `/teams/division/{d}`, qui sert aussi de secours si `/team/{id}` échoue en saison. Les budgets adverses alimentent la simulation des enchères (sinon, notre propre budget est supposé). Enfin, `/division/{d}/available-players` fait foi : tout joueur du pool absent de cette liste, et qui n'est pas à nous, est marqué indisponible (avertissement avec leur nombre).
5. **Clubs** (20 %) — noms de tous les clubs MPG.
6. **Pool de joueurs** (30 % puis 40 %) — saison en cours (**indispensable** : sans lui, le chargement échoue) et saison précédente (totaux seulement).
7. **Calendrier** (50 %) — `/championship-calendar` (avec token) + matchs récents et prochains présents dans le pool.
8. **Détail par joueur** (55 → 90 %) — voir 4.3.
9. **Période de la compétition** (92 %) — voir 4.1.
10. **Tournoi** (92 %) — joueurs éligibles, prix, contraintes, durée (voir 4.6).
11. **Matchs journée par journée** (92 → 99 %, avec token) — de la J1 à la fin de la période : résultats passés et affiches à venir.
12. **Ligue Super** — renumérotation des prestations des joueurs (voir 4.2).
13. **Statuts MPG** (99 %, avec token) — blessures, suspensions (voir 4.4).
13 bis. **Historique des statuts MPG** (99,3 %, avec token) — listes publiées avant chaque journée jouée de la saison en cours et de toutes les journées de la saison précédente (voir 4.4). Premier chargement : environ 50 requêtes pour un championnat national, 200 en Ligue Super (25 s constatées) ; ensuite lues en cache.
14. **Clubs du championnat et bilans** — voir 4.5.
15. **Journée en cours** (99,5 %) — ligue avec token et équipe : `WMPGMatchDay` (voir 4.7) ; tournoi rejoint : match du tour en cours.
16. **Enchères MPGStats** (99,7 %) — ligues seulement.
17. **Classement ClubElo** (99,8 %).
18. **Blessures Betinf** (99,9 %) — si `externalStatuses` ; voir 2.3 bis et 4.4.
19. **Dernier match des clubs** (99,95 %, avec token) — si `externalStatuses` : détail MPG du dernier match joué par chaque club, sorties sur blessure et cartons (voir 4.4).

Après le chargement, sur le thread de l'interface : application des corrections manuelles, puis recalcul du pipeline (au mercato, l'optimisation de l'effectif est lancée en arrière-plan ; aux autres étapes, évaluation et cotation seulement, l'optimisation de compo se lance à la demande). L'option « Forcer le rafraîchissement » retombe à faux après un chargement réussi.

**Erreurs.** Seuls le pool de joueurs, la liste des joueurs éligibles d'un tournoi et l'annulation interrompent le chargement (message d'erreur, données précédentes conservées). Tout le reste dégrade le jeu de données et ajoute un **avertissement** affiché à l'utilisateur (`WMPGMercatoDataSet::warnings`).

---

## 4. Règles métier appliquées à la lecture

### 4.1 Période de la compétition

La période (`league.firstGameweek` → `league.lastGameweek`, en journées **réelles** du championnat) borne le calendrier évalué.

- Ligue lancée (`liveState` connu) : de `firstRealGameWeek` à `firstRealGameWeek + totalGameWeeksWithPlayoffs - 1` ; les journées de playoffs = différence entre nombre de journées avec et sans playoffs.
- Ligue pas encore lancée : début = prochaine journée non jouée ; durée = (1 si aller simple, 2 sinon) × (coachs − 1) + journées de playoffs (élimination directe entre N qualifiés : ⌈log2 N⌉ journées). Avertissement « à vérifier ».
- Tournoi : voir 4.6.
- Bornée à [1, nombre de journées de la saison].

« Prochaine journée » : la plus petite journée ayant un match sans score. Un match sans score commencé depuis plus de 4 h est considéré comme terminé mais pas encore publié et ne compte pas (un match dure environ 2 h).

### 4.2 Ligue Super (championnat 7)

Chaque journée de la Ligue Super reprend une journée de chacun des quatre championnats (L1, PL, Liga, Serie A) ; les autres journées réelles ne comptent pas. Les matchs et prestations portent la journée de leur championnat réel. À la lecture :
- la compétition est détectée multi-championnats si des matchs appartiennent à un autre championnat ;
- chaque club reçoit son championnat réel (`realChampionshipId`) ;
- les matchs sont renumérotés dans les journées de la Ligue Super d'après `/championship-calendar` (`gameWeeks.N.matchesIds`) ; ceux des journées non reprises sont retirés ;
- les prestations des joueurs sont renumérotées de même (`competitionGameweeks` par club) ; une journée réelle non reprise est rattachée à la journée de compétition précédente (le match compte toujours pour la forme et le temps de jeu) ; un joueur transféré est situé par son adversaire ;
- le détail d'un joueur est lu sous son championnat réel.
Sans token (pas de calendrier MPG), la renumérotation est impossible : avertissement, calendrier et forme peu fiables.

### 4.3 Détail match par match des joueurs

Le pool ne donne que les totaux de la saison et les 3 derniers matchs. Le détail (`/championship-player-stats`) apporte toute la saison : minutes, note, buts (dont penaltys), passes, CSC, titularisation, et la **raison de chaque absence** (blessure, suspension, hors du groupe), qui permet de ne compter le temps de jeu que sur les matchs où le joueur était disponible.

**Saison précédente** (`LoadPreviousSeasonDetails`) : le même détail est lu pour tous les joueurs qui ont joué en N-1 dans le championnat, car la fenêtre glissante des évaluations a besoin des matchs un par un ([mercato, 3.1](mercato.md)). Une requête par joueur (4 en parallèle) au premier chargement d'un championnat, soit 200 à 350 requêtes et une vingtaine de secondes, davantage en Ligue Super (environ 1 400 joueurs) ; ensuite tout vient du cache, sans limite d'âge. Un détail qui compte moins de matchs notés que le pool (cache écrit pendant la saison) est relu, au plus tous les 30 jours. En cas d'échec, le joueur garde ses totaux N-1, répartis sur la saison.

- Option « Détail match par match » (`loadPlayerDetails`) : tous les joueurs ayant joué (plusieurs centaines de requêtes, cache 12 h) ; apporte aussi les résultats de tous les matchs. Toujours actif en **tournoi** (réel ou simulé) : les notes ne dépendent ainsi ni de l'équipe enregistrée ni de l'adversaire, et deux tournois aux mêmes règles donnent le même effectif.
- Sinon, au mercato : détail ciblé sur les **titulaires habituels ayant manqué des matchs** (au moins un match joué, au moins un match du club manqué, titulaire dans ≥ 60 % de ses matchs joués), les 150 plus fortes cotes au plus.
- En préparation de journée : les joueurs des deux effectifs du match à préparer.
- À la demande : le joueur sélectionné dans la fenêtre Joueur, s'il n'a pas encore son détail (téléchargé en arrière-plan, appliqué au jeu de données chargé jusqu'au prochain chargement).

### 4.4 Statuts (blessures, suspensions)

- **Source officielle** : liste MPG de la prochaine journée (`/championship-players-statuses/.../game-week/{n}`, repli sur `current-game-week`). Elle remplace tout statut déduit.
- **Liste incomplète** : MPG remplit la liste de la journée à venir progressivement (constaté : 16 joueurs en début de semaine contre 75 la semaine précédente). Un joueur absent de la liste garde donc son statut incertain / blessé / absent de la journée **précédente** s'il n'a pas rejoué depuis (une suspension, elle, est considérée comme purgée). Avertissement avec le nombre de statuts repris.
- **Sans aucune liste** (pas de token, ou erreur) : statut de secours déduit du dernier match joué par le club dans le pool : blessé, suspendu, ou absent (« hors du groupe » seulement pour un titulaire habituel, titulaire dans au moins la moitié des matchs du club).
- **Complément Betinf** (2.3 bis) : chaque entrée rapprochée est gardée dans `WMPGPlayerProfile::externalStatus` (affichée dans le panneau Joueur). MPG reste la référence : Betinf ne s'applique qu'à un joueur que MPG donne **disponible**, et jamais pour le rendre disponible. L'entrée est ignorée (« a rejoué ») si le joueur a joué un match daté après la mise à jour de l'entrée, ou, pour une suspension, si son club a joué depuis (suspension purgée). Le statut MPG d'origine reste dans `mpgAvailability`. Avertissement avec le nombre de joueurs complétés.
- **Dernier match de chaque club** (`WMPGApiDataProvider::LoadLastMatchEvents`) : pour le dernier match joué par chaque club (journée en cours comprise si le club a déjà joué ; en Ligue Super, y compris les journées réelles jouées après la dernière journée comptée, lues dans `/championship-matches/{c}/season/{s}/game-week/{n}` — une journée réelle ne compte comme jouée que si un quart des clubs l'ont jouée, à cause des matchs avancés, ex. un match de la J23 de Liga joué en décembre), `GET /championship-match/{mpg_championship_match_...}` (authentifié, ~300 Ko ; cache 1 h tant que le match a moins d'un jour, puis 30 jours). `home/away.substitutions` donne chaque remplacement avec son motif (`reason` : `tactical`, `injury`...), le joueur sorti (`subOff`) et la minute (`time`) ; `home/away.bookings` chaque carton (`playerId` avec ou sans préfixe, `type` : `yellow`, `secondYellow`, `straightRed`, `reason`, `time`). Un joueur sorti pour `injury` que MPG et Betinf donnent disponible passe **incertain** (gravité inconnue). Un joueur expulsé (`straightRed`, `secondYellow`), ou dont le jaune atteint un seuil de suspension du championnat, passe **suspendu** s'il est disponible ou incertain (Betinf compris). Seuils 2026-27 (`YellowSuspends`, vérifiés le 2026-12-20) : Liga chaque 5e jaune ; Premier League 5e avant la 19e journée, 10e avant la 32e, 15e ; Serie A 5e (puis 10e, 14e, 17e et chacun à partir du 19e, non confirmé) ; Ligue des champions 4e, 6e, 8e... (nouvelle règle UEFA 2026-27) ; Ligue 1 et Ligue 2 non traitées (5 jaunes, mais la suspension part du mardi qui suit la commission de discipline, pas du prochain match ; le rouge, lui, suspend pour le match suivant). Le nombre de jaunes de la saison vient du pool (`stats.totalYellowCards`, par compétition : jaunes de C1 dans le pool de la Ligue des champions) ; le pool est mis à jour avec retard, le match n'y est compté que si le joueur y a un statut ou une note pour ce match (`WMPGPlayerSeasonStats::countedUntil`), sinon les jaunes du match s'ajoutent. Constaté : Araujo (Liverpool), 4 jaunes au pool, 5e jaune en J16 de Premier League, non listé par MPG le lendemain. L'événement est gardé dans `WMPGPlayerProfile::lastMatchEvent` (affiché dans le panneau Joueur, avec « statut MPG / Betinf prime » quand une liste lui donne déjà un statut). Contrôle : pour les matchs déjà traités par MPG, tous les expulsés et 5e jaunes détectés figuraient suspendus dans la liste MPG. Constaté le 2026-12-20 : Expósito (Espanyol) sorti blessé à la 73e en J17, absent de la liste MPG de la J17 comme de la J18 et de Betinf (mis à jour avant le match). Ordre de priorité du statut avant corrections manuelles (`SourceAvailability()`) : liste MPG, suspension au dernier match, Betinf, sortie sur blessure. Coupé avec `externalStatuses` (post mortem, backtests).
- **Historique** (`WMPGApiDataProvider::LoadStatusHistory`) : la même liste pour chaque journée **jouée** de la saison en cours, et pour toutes les journées de la saison précédente (34 en Ligue 1 et Ligue 2, 38 ailleurs ; vérifié le 2026-12-20 : l'endpoint répond pour 2024 et 2025). Championnats 1 à 5 ; en Ligue Super, le championnat réel de chaque club, les journées réelles étant converties en journées de la compétition pour la saison en cours. Résultat : `WMPGPlayerSeasonStats::statusHistory` (journée → 1 incertain, 2 blessé, 3 suspendu, 4 / 5 match reporté / avancé, 6 absent ; joueur non listé = disponible) et `statusHistoryGameweeks` (listes lues). Cache : saison précédente sans limite ; saison en cours 30 jours, 6 h pour la dernière journée jouée. « Forcer le rafraîchissement » ne relit pas ces listes. Les échecs sont regroupés en un seul avertissement. Les backtests (`WMPGTruncateSeason`) retirent les journées à partir de la journée testée. Utilisation : paramètre `data.statusHistory` de l'évaluation ([mercato, 3.4](mercato.md)).
- Les corrections manuelles s'appliquent ensuite (2.5). Elles se rapportent toujours au statut **MPG** (une correction n'est pas « contredite » parce que Betinf a complété le statut) ; sans correction, le statut retenu est celui de MPG complété par Betinf (`SourceAvailability()`).

### 4.5 Bilans des clubs

- Saison en cours : si les résultats connus couvrent au moins 80 % des matchs attendus (journées jouées × clubs / 2), les matchs (`fixtures`) servent directement à la force des clubs, avec domicile / extérieur. Sinon, le bilan est reconstruit depuis le pool : buts marqués = somme des buts des joueurs du club, buts encaissés = somme des buts encaissés par ses gardiens, tout rangé en « domicile ».
- Saison précédente : reconstruite depuis le pool N-1, de la même manière.
- Les clubs retenus sont ceux des joueurs du pool ; le nom vient de `/championship-clubs` (identifiant à défaut).

### 4.6 Tournois

- **Prix** : prix d'achat = **cote** du joueur, ni plus ni moins (vérifié : les équipes MPG sont payées à la cote). Le champ `price` des tournois sponsorisés est ignoré (avertissement s'il diffère).
- **Contraintes de l'organisateur** appliquées aux joueurs éligibles : clubs exclus, nationalités exclues, âge min / max (à la date de référence du tournoi), cote min / max ; joueurs par club au plus (`playersByClub`, -1 ou 0 = pas de limite). Les contraintes sont affichées en clair.
- **Effectif** : **18 joueurs au plus, sans minimum ni quota par poste** (vérifié le 2026-12-26 dans le client web MPG et sur des équipes adverses de 10 à 18 joueurs). Le minimum 2 / 6 / 6 / 4 ne concerne que les ligues. Une fois le tournoi lancé, les joueurs possédés sont verrouillés.
- **Tours** : élimination directe, un tour par journée ; nombre de tours = ⌈log2(coachs inscrits au premier tour)⌉ (+1 s'il y a un tour préliminaire). Le calendrier n'est évalué que sur les **4 premiers tours** (il faut passer les premiers pour jouer les suivants).
- **Simulation de tournoi** (bouton « Simuler » de l'écran de choix) : tout le championnat au prix de la cote, budget et limite par club choisis, 128 coachs. Identifiant `simulation_tournament_<championnat>_<budget>_<limite>`.
- Pas d'enchères (MPGStats non chargé), pas d'effectif possédé.
- Tournoi rejoint : le match du tour en cours est lu (`round = journée réelle suivante − journée de départ + 1`, repli sur le tour précédent pendant la journée), avec les deux effectifs, la compo enregistrée ou le direct. Terrain neutre : l'attaquant gagne les égalités.

### 4.7 Journée en cours (`WMPGMatchDay`)

Chargée pour une ligue avec token et une équipe.

- **Étape** (`phase`) : statut de la division (relu à chaque chargement), sinon du dashboard (lu à l'ouverture de l'application, donc parfois périmé) — 5 → saison terminée ; 4 → match en cours si `isLive`, sinon préparation ; autre → mercato. `isLive` n'existe que dans le dashboard : il y est relu à chaque chargement d'une ligue (`RefreshLeagueState`) ; en cas d'échec, l'ancienne valeur est gardée, avec un avertissement.
- **Journées** : `currentGameWeek` désigne la journée MPG en préparation, ou en cours pendant le direct. Le match suivi en direct est celui de la journée en cours (ou de la dernière jouée en préparation) ; le match préparé est le suivant. Journée réelle = `championshipGameWeekNumber` du match, sinon `firstRealGameWeek + journée MPG − 1`.
- **Égalité de but MPG** (`tieBreak`) : ligue aller-retour → l'équipe à domicile l'emporte ; aller simple → l'attaquant l'emporte des deux côtés.
- **Lu pour la préparation** : adversaire, domicile / extérieur, compo enregistrée sur MPG (`savedLineup`), bonus restants (de la compo, sinon de l'équipe), remplacements live autorisés par la ligue (`gameSettings.liveSubstitutesAvailable`) et mode choisi sur la compo enregistrée (`isLiveSubstitutesEnabled`), compo d'origine de l'adversaire à la journée précédente, et — si un bonus reste — l'affiche de tous les matchs suivants (`futureMatches`, pour valoriser un bonus gardé).
- **Direct** : détail du match (`/division-match/{id}`) avec notes en direct et avancement des matchs réels ; un match validé porte la compo finale (remplacements appliqués).
- **Calendrier domicile / extérieur** (`league.homeByGameweek`) : jusqu'à 10 affiches à partir de la journée à préparer (de la J1 au mercato), utilisées par la simulation des effectifs candidats. En mercato d'avant-saison, la division n'a souvent pas encore d'affiches : rien n'est lu, sans avertissement.

---

## 5. Structures de données principales

### `WMPGCompetition` — compétition sélectionnée

| Champ                                                                  | Signification                                                    |
| ---------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `type`                                                                 | `League` ou `Tournament`                                         |
| `id`                                                                   | identifiant MPG (`leagueId` / `tournamentId`), ou `simulation_…` |
| `name`                                                                 | nom affiché                                                      |
| `divisionId`                                                           | division de la ligue (`/division/{id}`)                          |
| `teamId`                                                               | notre équipe ; vide si on n'est pas inscrit                      |
| `championshipId`                                                       | 0 si inconnu (lu ensuite dans la compétition)                    |
| `divisionStatus`, `isLive`                                             | état de la ligue selon le dashboard                              |
| `usersQuantity`, `startInSeconds`                                      | tournois publics : inscrits, délai avant le début                |
| `simulatedBudget` (250), `simulatedPlayersByClub` (3, 0 = sans limite) | simulation de tournoi                                            |

Une **simulation de ligue** (`simulation_<championnat>`) n'a ni division ni équipe : seules les données publiques sont lues (et les données authentifiées du championnat si un token est présent) ; le contexte de la ligue (coachs, budget…) garde ses valeurs par défaut et se règle dans l'onglet Mercato.

### `WMPGMercatoDataSet` — jeu de données neutre

| Champ                                | Contenu                                                                                                                                                                                                                                                |
| ------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `league` (`WMPGLeagueContext`)       | compétition, championnat, saison, coachs (8 par défaut), budget (500), effectif minimal par poste (2/6/6/4), effectif maximal (30, ou `gameSettings.squadRestrictions` : total ou par poste), période (`firstGameweek`, `lastGameweek`, `playoffGameweeks`), aller simple, calendrier domicile / extérieur connu |
| `mercato` (`WMPGMercatoState`)       | tour de mercato, budget restant, joueurs possédés (avec prix payé), joueurs déjà pris par d'autres coachs, budget restant de chaque adversaire, nos offres du tour en cours                                                                                                                                              |
| `players` (`WMPGPlayerProfile`)      | tous les joueurs du championnat                                                                                                                                                                                                                        |
| `clubs` (`WMPGClubProfile`)          | clubs du championnat, par identifiant                                                                                                                                                                                                                  |
| `fixtures` (`WMPGFixture`)           | matchs réels connus (joués ou à venir), triés par journée puis date                                                                                                                                                                                    |
| `matchDay` (`WMPGMatchDay`)          | journée en cours (ligue avec token)                                                                                                                                                                                                                    |
| `tournament` (`WMPGTournamentRules`) | tournoi : prix fixes par joueur éligible, limite par club, coachs, tours, journée de départ, contraintes lisibles                                                                                                                                      |
| `warnings`                           | données manquantes ou déduites pendant le chargement                                                                                                                                                                                                   |
| `sourceDescription`                  | résumé de la source (championnat, saison, nombre de joueurs et de matchs)                                                                                                                                                                              |

### `WMPGPlayerProfile`

Identité (`id`, prénom, nom, club), poste MPG et poste fin, cote (≥ 1), statistiques de la saison en cours et de la précédente (`WMPGPlayerSeasonStats` : matchs du club, matchs joués, titularisations, minutes, note moyenne, buts dont penaltys, passes, clean sheets, détail par match du plus ancien au plus récent, `matchesComplete` si le détail couvre toute la saison, historique des statuts MPG publiés `statusHistory`), disponibilité, valeurs MPG avant corrections, marché des enchères MPGStats.

Chaque match (`WMPGPlayerMatchStats`) : journée (de la compétition), adversaire, domicile, joué, titulaire, minutes, note, buts, penaltys, CSC, passes, raison de l'absence (4 blessé, 5 suspendu, 6 hors du groupe). `Unavailable()` : absent sur blessure ou suspension.

### `WMPGClubProfile` et `WMPGFixture`

Club : identifiant, nom, nom court, bilans de la saison en cours et précédente (buts pour / contre, domicile / extérieur), championnat réel et correspondance des journées (Ligue Super), historique Elo.

Match réel : identifiant, journée de la compétition, date ISO, championnat réel et journée réelle, clubs, score (si joué).

### `WMPGMatchDay`, `WMPGDivisionMatch`, `WMPGLineupIds`

- `WMPGMatchDay` : étape, division, notre équipe, adversaire, match à préparer, domicile, tournoi, journées MPG / réelle / total, règle d'égalité, capitaine autorisé, équipes des coachs (`WMPGCoachTeam` : nom, abréviation, effectif, bonus restants), compo enregistrée, bonus restants, compo précédente de l'adversaire, matchs suivants, match en direct.
- `WMPGDivisionMatch` (lu par `WMPGMatchParser`) : match entre coachs prêt pour le moteur (`WMPGMatch` : joueurs + deux feuilles de match), statut, scores et résultats officiels (note bonus, buts MPG, buts annulés) pour valider le moteur, période et minute des matchs réels. Un joueur sans note est « à venir » tant que son match réel n'est pas terminé, puis « n'a pas joué ». Les cases Rotaldo sont lues comme vides.
- `WMPGLineupIds` : compo par identifiants (composition, 11 titulaires dans l'ordre MPG, banc, capitaine, remplacements tactiques avec seuil, bonus et cible) ; indépendante des indices d'un `WMPGMatch`.

---

## 6. Options et paramètres

### 6.1 Options de chargement (`WMPGLoadOptions`)

| Identifiant         | Défaut | Où                                                   | Effet                                                                                                                                                                                                                    |
| ------------------- | ------ | ---------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `forceRefresh`      | faux   | case « Forcer le rafraîchissement » (onglet Mercato) | Ignore le cache frais et relit toutes les ressources ; le cache périmé reste un secours si le réseau échoue. MPGStats : relu ; ClubElo : seul le classement du jour est relu. Retombe à faux après un chargement réussi. |
| `loadPlayerDetails` | faux   | case « Détail match par match » (onglet Mercato)     | Détail complet de chaque joueur ayant joué (plusieurs centaines de requêtes, long au premier chargement, cache 12 h). Sinon détail ciblé (4.3), sauf en tournoi (toujours complet).                                                                          |
| `clubEloHistory`    | faux   | post mortem, self-tests                              | Charge aussi le classement ClubElo de la veille de chaque journée jouée (un téléchargement par journée la première fois).                                                                                                |
| `cancelRequested`   | aucun  | bouton d'annulation                                  | Arrête le chargement entre deux requêtes (erreur « Chargement annulé »).                                                                                                                                                 |

### 6.2 Options de l'interface (`WMPGAppState`)

| Identifiant                          | Défaut                          | Effet                                                                         |
| ------------------------------------ | ------------------------------- | ----------------------------------------------------------------------------- |
| `autoRecalculate`                    | faux                            | Recalcul du pipeline à chaque modification de paramètre ; sinon à la demande. Enregistré dans `settings.json` (section `interface`). |
| Simulation de tournoi : budget       | 250 (borné 18…2000)             | Budget du tournoi fictif.                                                     |
| Simulation de tournoi : max par club | 3 (borné 0…18, 0 = sans limite) | Limite de joueurs par club du tournoi fictif.                                 |

### 6.3 Constantes internes (non réglables dans l'interface)

| Constante                                        | Valeur                                            | Rôle                                                     |
| ------------------------------------------------ | ------------------------------------------------- | -------------------------------------------------------- |
| Durées de cache API MPG                          | voir tableau 2.1                                  | Fraîcheur de chaque ressource                            |
| Cache MPGStats                                   | 7 jours (liste), 24 h (championnat, prix récents) | 60 prix récents au plus par jour et par championnat      |
| Cache ClubElo                                    | 24 h (jour même), illimité (dates passées)        |                                                          |
| `MAX_TARGETED_DETAILS`                           | 150                                               | Détails ciblés au plus en mercato                        |
| Seuil « titulaire habituel » (détail ciblé)      | ≥ 60 % de titularisations parmi les matchs joués  | Sélection du détail ciblé                                |
| Seuil « titulaire habituel » (statut de secours) | titulaire dans ≥ 50 % des matchs du club          | « Hors du groupe » → absent                              |
| Match sans score considéré terminé               | commencé depuis plus de 4 h                       | Détermination de la prochaine journée                    |
| Couverture des résultats pour les bilans         | ≥ 80 % des matchs attendus                        | Résultats réels plutôt que reconstruction depuis le pool |
| `EVALUATED_ROUNDS` (tournoi)                     | 4                                                 | Tours évalués dans le calendrier                         |
| Affiches lues pour domicile / extérieur          | 10 journées                                       | `league.homeByGameweek`                                  |
| Pages de tournois publics                        | 20 au plus                                        | Garde-fou de pagination                                  |
| ClubElo : clubs minimum par classement           | 200                                               | Rejet des réponses invalides                             |
| ClubElo : pause entre téléchargements            | 1 s                                               | Ménager le site bénévole                                 |
| Saison par défaut                                | année courante si mois ≥ juillet, sinon année − 1 | Si `/championships/active` ne répond pas                 |
| Journées par défaut                              | 38                                                | Idem                                                     |
| `client-version`                                 | 13.7.0                                            | En-tête attendu par l'API MPG                            |

---

## 7. Threads et cohérence

- Le chargement s'exécute sur un `std::thread` (`WMPGLoadTask`) ; un seul à la fois (un clic pendant un chargement est ignoré). L'étape, l'avancement, le résultat et l'erreur sont protégés par un mutex ; l'interface les relève à chaque image.
- Le job travaille sur des **copies** (client MPG avec son token, compétition, options, dossier de cache) : l'interface peut se reconnecter pendant un chargement sans interférence.
- L'annulation est coopérative : testée entre les requêtes ; elle interrompt le chargement par une exception, y compris pendant la phase « journée en cours » : aucune donnée partielle n'est publiée.
- À la fermeture, la tâche demande l'annulation et attend la fin du thread.

---

## 8. Avertissements possibles (liste indicative)

- Données en cache (périmées) utilisées pour … (réseau ou API indisponible).
- Nombre de coachs inconnu : valeur par défaut utilisée.
- Championnat inconnu : Ligue 1 utilisée par défaut.
- Championnat multiple (Ligue Super) sans calendrier MPG : journées mélangées.
- Journées de la compétition déduites des règles de la ligue : à vérifier.
- N joueur(s) proposés par MPG exclus par les contraintes du tournoi ; N prix de tournoi différents de la cote.
- N journée(s) de la période sans affiche connue (playoffs, tirage à venir) : facteur calendrier neutre.
- Statuts MPG incomplets : N blessure(s) / absence(s) de la journée précédente reprise(s).
- Statuts MPG indisponibles : un titulaire habituel absent du dernier match est considéré comme absent.
- Tournoi : aucun match trouvé pour le tour N (équipe éliminée ?).
- Enchères MPGStats indisponibles (prix de marché estimé) ; aucun joueur reconnu ; prix récents absents pour certains joueurs.
- Classement ClubElo indisponible ; clubs non reconnus.

---

## 9. Limites connues

- L'API MPG n'est pas documentée : un changement de format côté MPG peut dégrader silencieusement certaines lectures (champ ignoré, valeur par défaut). Les avertissements et le cache brut permettent de diagnostiquer.
- Les dates de match sont comparées en texte avec l'heure UTC courante : cela suppose des dates MPG en UTC sans fuseau explicite.
- Les ressources authentifiées du cache ne sont pas cloisonnées par compte.
- Le fichier de corrections est réécrit en entier à chaque modification ; s'il est illisible au chargement, la prochaine modification l'écrase.
