#include "WMPGKnapsackSquadOptimizer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>

namespace
	{
	constexpr double NEG_INFINITY = -std::numeric_limits<double>::infinity();
	constexpr double CLUB_LIMIT_PENALTY = 1000.0;

	const char* PositionKey(std::size_t position)
		{
		return WMPGPositionShortName(WMPGPositionFromIndex(position));
		}

	std::string PairKey(std::size_t a, std::size_t b)
		{
		return std::string("club.pair.") + PositionKey(a) + PositionKey(b);
		}

	// Mesures --clubtest (moyenne de trois ecarts de force), valeurs negatives ou bruit ramenes a 0.
	const double DEFAULT_PAIR_POINTS[WMPG_POSITION_COUNT][WMPG_POSITION_COUNT] =
		{
			{ 0.0, 0.021, 0.009, 0.0 },
			{ 0.021, 0.0, 0.009, 0.0 },
			{ 0.009, 0.009, 0.0, 0.009 },
			{ 0.0, 0.0, 0.009, 0.015 },
		};

	struct Candidate
		{
		std::size_t playerIndex = 0;
		int cost = 0;
		double effectiveScore = 0.0;
		bool owned = false;
		bool playable = false;              // Probabilite de jouer suffisante (regle de profondeur).
		const WMPGPlayerEvaluation* evaluation = nullptr;
		};

	struct Settings
		{
		std::array<int, WMPG_POSITION_COUNT> starters = { 1, 3, 4, 3 };
		std::array<int, WMPG_POSITION_COUNT> minimum = {};
		std::array<int, WMPG_POSITION_COUNT> maximum = {};
		std::array<double, WMPG_POSITION_COUNT> positionWeight = {};
		std::array<int, WMPG_POSITION_COUNT> budgetCap = {};
		std::array<double, WMPG_POSITION_COUNT> benchFirst = {};
		double benchOther = 0.12;
		int clubMaxPlayers = 3;
		double starterPairPenalty = 4.0;
		// Cout d'une paire de titulaires du meme club selon les postes, en points de match par journee
		// (converti en note si l'evaluateur note en points de match).
		std::array<std::array<double, WMPG_POSITION_COUNT>, WMPG_POSITION_COUNT> pairPoints = {};
		double scorePerPoint = 0.0;

		// Profondeur : au moins (titulaires + depth) joueurs jouables par poste.
		std::array<int, WMPG_POSITION_COUNT> depth = {};
		double playableThreshold = 0.4;
		bool keeperRotation = true;
		// Joueurs jouables existants par poste : le besoin de profondeur ne peut pas les depasser (-1 : pas de borne).
		std::array<int, WMPG_POSITION_COUNT> playableLimit = { -1, -1, -1, -1 };
		int Need(std::size_t position) const
			{
			const int need = std::max(0, std::min(maximum[position], starters[position] + depth[position]));
			return playableLimit[position] >= 0 ? std::min(need, playableLimit[position]) : need;
			}

		// Valeur du joueur au rang 'rank' de son poste : note effective x poids du poste x poids de la place.
		// Un remplacant non jouable ne vaut rien (il ne pallierait aucune absence).
		double SlotValue(const Candidate& candidate, std::size_t position, int rank) const
			{
			if (rank >= starters[position] && !candidate.playable) return 0.0;
			return candidate.effectiveScore * positionWeight[position] * SlotWeight(position, rank);
			}

		double SlotWeight(std::size_t position, int rank) const
			{
			if (rank < starters[position]) return 1.0;
			if (rank == starters[position]) return benchFirst[position];
			return benchOther;
			}
		};

	// Paire de gardiens : chaque journee, le meilleur des deux selon les affiches est titulaire, l'autre le
	// remplace s'il ne joue pas. Un second gardien moyen vaut donc par les journees ou il a la meilleure affiche.
	bool HasGameweekScores(const Candidate& candidate)
		{
		return candidate.evaluation != nullptr && !candidate.evaluation->gameweekScores.empty();
		}

	// Par journee g, avec vX = P(jouer X) x note de X s'il joue en g : le gardien a la meilleure valeur est
	// titulaire, l'autre ne compte que s'il ne joue pas : max + (1 - P(jouer titulaire)) x autre. Moyenne sur
	// les journees.
	double KeeperPairValue(const Candidate& a, const Candidate& b)
		{
		const auto& scoresA = a.evaluation->gameweekScores;
		const auto& scoresB = b.evaluation->gameweekScores;
		const double playA = std::clamp(a.evaluation->startProbability, 0.0, 1.0);
		const double playB = std::clamp(b.evaluation->startProbability, 0.0, 1.0);
		const std::size_t count = std::min(scoresA.size(), scoresB.size());
		if (count == 0) return 0.0;

		double total = 0.0;
		for (std::size_t g = 0; g < count; ++g)
			{
			const double valueA = playA * scoresA[g];
			const double valueB = playB * scoresB[g];
			total += valueA >= valueB ? valueA + (1.0 - playA) * valueB : valueB + (1.0 - playB) * valueA;
			}
		return total / count;
		}

	// Valeur d'un ensemble de joueurs d'un meme poste (tries par note effective decroissante).
	double PositionValue(const std::vector<const Candidate*>& sorted, std::size_t position, const Settings& settings)
		{
		double value = 0.0;

		// Gardiens : la paire titulaire + remplacant est evaluee journee par journee.
		if (position == 0 && settings.keeperRotation && sorted.size() >= 2 && HasGameweekScores(*sorted[0]) && HasGameweekScores(*sorted[1]))
			{
			value = KeeperPairValue(*sorted[0], *sorted[1]) * settings.positionWeight[0];
			for (std::size_t rank = 2; rank < sorted.size(); ++rank)
				value += settings.SlotValue(*sorted[rank], 0, static_cast<int>(rank));
			return value;
			}

		for (std::size_t rank = 0; rank < sorted.size(); ++rank)
			value += settings.SlotValue(*sorted[rank], position, static_cast<int>(rank));

		return value;
		}

	// Programmation dynamique d'un poste : meilleure valeur pour exactement k joueurs, j joueurs jouables
	// (plafonne au besoin de profondeur) et exactement b credits.
	//
	// Sac a dos 0/1 a trois dimensions. Les candidats sont parcourus par note effective decroissante : le
	// k-ieme joueur pris occupe donc le rang k du poste (titulaire si k < titulaires, puis 1er remplacant...),
	// ce qui permet de connaitre son poids de place au moment de le prendre :
	//   best[k + 1][min(need, j + jouable)][b + cout] = max(..., best[k][j][b] + SlotValue(candidat, rang k)).
	// Un joueur deja possede (cout 0) est obligatoire : les etats qui ne le prennent pas sont supprimes.
	// taken memorise, pour chaque objet et chaque etat atteint en le prenant, l'indice j precedent (+1) :
	// la reconstruction remonte les objets du dernier au premier.
	struct PositionTable
		{
		int maxCount = 0;
		int need = 0;
		int maxBudget = 0;

		std::vector<double> best;       // [k][j][b]
		std::vector<uint8_t> taken;     // [item][k][j][b] : (j precedent + 1) si l'objet est pris, 0 sinon.

		std::size_t Index(int k, int j, int b) const { return (static_cast<std::size_t>(k) * (need + 1) + j) * (maxBudget + 1) + b; }
		double& At(int k, int j, int b) { return best[Index(k, j, b)]; }
		uint8_t& Taken(std::size_t item, int k, int j, int b) { return taken[item * best.size() + Index(k, j, b)]; }
		};

	PositionTable SolvePosition(const std::vector<Candidate>& items, std::size_t position, int maxCount, int need, int maxBudget, const Settings& settings)
		{
		PositionTable table;
		table.maxCount = maxCount;
		table.need = need;
		table.maxBudget = maxBudget;
		table.best.assign(static_cast<std::size_t>(maxCount + 1) * (need + 1) * (maxBudget + 1), NEG_INFINITY);
		table.taken.assign(items.size() * table.best.size(), 0);
		table.At(0, 0, 0) = 0.0;

		int forced=0, forcedPlayable=0, reachable=0;
		int remainingForced=static_cast<int>(std::count_if(items.begin(),items.end(),[](const Candidate& p){return p.owned;}));
		for (std::size_t i = 0; i < items.size(); ++i)
			{
			const Candidate& item = items[i];
			const int add = item.playable ? 1 : 0;
			// k doit laisser la place aux joueurs imposes restants. j ne peut
			// ni depasser k, ni tomber sous le nombre de jouables imposes.
			const int last = std::min(static_cast<int>(i), maxCount-1-remainingForced+(item.owned ? 1 : 0));
			const int maxSpend = std::min(maxBudget-item.cost,reachable);
			reachable = std::min(maxBudget,reachable+item.cost);

			if (item.owned)
				{
				// Joueur deja possede : il doit etre pris.
				std::vector<double> next(table.best.size(), NEG_INFINITY);

				for (int k = last; k >= forced; --k)
					for (int j = std::min(need,forcedPlayable); j <= std::min(need,k); ++j)
						for (int b = maxSpend; b >= 0; --b)
							{
							const double current = table.At(k, j, b);
							if (current == NEG_INFINITY) continue;

							const int nj = std::min(need, j + add);
							const std::size_t index = table.Index(k + 1, nj, b + item.cost);
							const double candidate = current + settings.SlotValue(item, position, k);
							if (candidate > next[index])
								{
								next[index] = candidate;
								table.Taken(i, k + 1, nj, b + item.cost) = static_cast<uint8_t>(j + 1);
								}
							}

				table.best = std::move(next);
				++forced;
				forcedPlayable += add;
				--remainingForced;
				continue;
				}

			for (int k = last; k >= forced; --k)
				for (int j = std::min(need,forcedPlayable); j <= std::min(need,k); ++j)
					for (int b = maxSpend; b >= 0; --b)
						{
						const double current = table.At(k, j, b);
						if (current == NEG_INFINITY) continue;

						const int nj = std::min(need, j + add);
						const double candidate = current + settings.SlotValue(item, position, k);
						double& target = table.At(k + 1, nj, b + item.cost);

						if (candidate > target)
							{
							target = candidate;
							table.Taken(i, k + 1, nj, b + item.cost) = static_cast<uint8_t>(j + 1);
							}
						}
			}

		return table;
		}

	std::vector<std::size_t> Reconstruct(PositionTable& table, const std::vector<Candidate>& items, int k, int j, int b)
		{
		std::vector<std::size_t> chosen;

		for (std::size_t i = items.size(); i-- > 0;)
			{
			if (k <= 0) break;

			if (const int taken = table.Taken(i, k, j, b))
				{
				chosen.push_back(i);
				b -= items[i].cost;
				k--;
				j = taken - 1;
				}
			}

		return chosen;
		}
	}

WMPGKnapsackSquadOptimizer::WMPGKnapsackSquadOptimizer()
	{
	m_parameters.SetCurrentGroup("Formation et effectif");

	m_parameters.AddInt("formation.D", "Defenseurs titulaires", 3, 3, 5, "Formation cible : 3-4-3 par defaut.");
	m_parameters.AddInt("formation.M", "Milieux titulaires", 4, 2, 5, "Formation cible : 3-4-3 par defaut.");
	m_parameters.AddInt("formation.A", "Attaquants titulaires", 3, 1, 4, "Formation cible : 3-4-3 par defaut.");
	m_parameters.AddFloat("defense.bonusValue", "Valeur du bonus de defense", 0.077, 0.0, 0.3, "Points de match par journee rapportes par un point de bonus de defense sur un defenseur titulaire (+0,5 chacun a 4 defenseurs, +1 a 5). 0 : bonus ignore.");

	// 10 / 10 / 7 (2026-12-17) : les anciens plafonds 8 / 8 / 6 bridaient la generation des effectifs
	// candidats (The league, PL : 1,423 pts par journee simulee contre 1,344), meme quand l'effectif retenu ne les atteint pas.
	const std::array<int, WMPG_POSITION_COUNT> defaultMaximum = { 2, 10, 10, 7 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddInt(std::string("squad.max.") + PositionKey(position), std::string("Effectif max (") + PositionKey(position) + ")",
			defaultMaximum[position], 1, 12, "Nombre maximal de joueurs a ce poste (le minimum MPG est toujours respecte).");

	m_parameters.SetCurrentGroup("Profondeur de l'effectif");

	const std::array<int, WMPG_POSITION_COUNT> defaultDepth = { 1, 2, 2, 2 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddInt(std::string("depth.") + PositionKey(position), std::string("Remplacants jouables (") + PositionKey(position) + ")",
			defaultDepth[position], 0, 5, "Nombre minimal de joueurs jouables au-dela des titulaires de la formation : une blessure ne doit pas obliger a aligner un joueur qui ne joue jamais.");
	m_parameters.AddFloat("depth.minStartProbability", "Seuil d'un joueur jouable", 0.4, 0.0, 1.0,
		"Probabilite de jouer minimale pour compter dans la profondeur (un fantome ou un blesse de longue duree n'en fait pas partie).");
	m_parameters.AddBool("depth.inTournament", "Profondeur aussi en tournoi", true,
		"Applique aussi les remplacants jouables en tournoi : l'effectif reste le meme pendant tout le tournoi, un titulaire absent y est remplace par le banc.");
	m_parameters.AddBool("tournament.freeSize", "Effectif libre en tournoi", true,
		"MPG accepte en tournoi tout effectif de 18 joueurs au plus, sans minimum par poste : le banc peut etre raccourci pour mieux payer les titulaires (deux gardiens sont toujours pris). Decoche : 18 joueurs exactement, avec les minimums des ligues (2 G, 6 D, 6 M, 4 A).");
	m_parameters.AddBool("gk.rotation", "Second gardien selon les affiches", true,
		"Les deux gardiens sont choisis ensemble : chaque journee, celui qui a la meilleure affiche joue. Un second gardien moyen au calendrier complementaire est ainsi valorise.");


	m_parameters.SetCurrentGroup("Valeur des places");

	const std::array<double, WMPG_POSITION_COUNT> defaultWeight = { 1.0, 0.6, 1.0, 1.2 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddFloat(std::string("weight.") + PositionKey(position), std::string("Poids du poste (") + PositionKey(position) + ")",
			defaultWeight[position], 0.0, 3.0, "Importance d'un point de note a ce poste. Un poids faible en defense pousse vers une defense peu chere.");

	const std::array<double, WMPG_POSITION_COUNT> defaultBenchFirst = { 0.08, 0.3, 0.35, 0.35 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddFloat(std::string("bench.first.") + PositionKey(position), std::string("Poids 1er remplacant (") + PositionKey(position) + ")",
			defaultBenchFirst[position], 0.0, 1.0,
			"Valeur du premier remplacant du poste (profondeur pour pallier les forfaits). Faible pour les gardiens, qui sont rarement remplaces.");
	m_parameters.AddFloat("bench.other", "Poids autres remplacants", 0.12, 0.0, 1.0,
		"Valeur des remplacants suivants.");
	m_parameters.AddFloat("gk.reliabilityExponent", "Exigence de fiabilite du gardien", 1.0, 0.0, 4.0,
		"La note d'un gardien est multipliee par (probabilite de titularisation)^exposant.");

	m_parameters.SetCurrentGroup("Budget");

	m_parameters.AddInt("price.basis", "Prix utilise (0 = conseille, 1 = max)", 0, 0, 1,
		"Mise utilisee pour verifier le budget de l'effectif.");
	m_parameters.AddInt("budget.unspent", "Credits gardes en reserve", 0, 0, 200,
		"Credits a ne pas engager (mercato d'hiver, rattrapage...).");

	const std::array<double, WMPG_POSITION_COUNT> defaultShare = { 0.15, 0.25, 1.0, 1.0 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddFloat(std::string("budget.maxShare.") + PositionKey(position), std::string("Part max du budget (") + PositionKey(position) + ")",
			defaultShare[position], 0.0, 1.0, "Part maximale du budget consacree a ce poste.");
	// Gardiens plafonnes a 45 : la note d'un gardien est quasi imprevisible d'apres sa moyenne (backtest),
	// on evite de surencherir sur un ecart de niveau qui ne se realise pas.
	const std::array<int, WMPG_POSITION_COUNT> defaultMaxCredits = { 45, 0, 0, 0 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddInt(std::string("budget.maxCredits.") + PositionKey(position), std::string("Mise max sur la ligne (") + PositionKey(position) + ")",
			defaultMaxCredits[position], 0, 1000, "Total maximal des nouvelles mises sur ce poste, surencheres comprises (0 = pas de plafond). "
			"Un plafond trop bas peut rendre l'effectif impossible.");

	m_parameters.SetCurrentGroup("Disponibilite");

	m_parameters.AddBool("exclude.injured", "Exclure les blesses et absents", true,
		"Les joueurs blesses ou absents ne sont jamais proposes (sauf s'ils sont deja dans l'effectif).");
	m_parameters.AddBool("exclude.suspended", "Exclure les suspendus", false,
		"Les joueurs suspendus ne sont jamais proposes (une suspension ne dure en general qu'un match).");
	m_parameters.AddBool("exclude.uncertain", "Exclure les incertains", false,
		"Les joueurs incertains ne sont jamais proposes.");

	m_parameters.SetCurrentGroup("Diversification");

	m_parameters.AddInt("club.maxPlayers", "Joueurs max par club", 3, 1, 10,
		"Limite le nombre de joueurs d'un meme club (risque de mauvais match commun).");
	m_parameters.AddFloat("club.starterPairPenalty", "Penalite titulaires du meme club", 4.0, 0.0, 30.0,
		"Penalite pour chaque paire de titulaires issus du meme club. Utilisee seulement avec l'evaluateur a criteres ponderes ; avec les points de match, voir le tableau des paires.");

	m_parameters.SetCurrentGroup("Titulaires du meme club (points de match)");
	for (std::size_t a = 0; a < WMPG_POSITION_COUNT; ++a)
		for (std::size_t b = a; b < WMPG_POSITION_COUNT; ++b)
			{
			if (a == 0 && b == 0) continue;
			WMPGParameter& pair = m_parameters.AddFloat(PairKey(a, b), std::string(WMPGPositionName(WMPGPositionFromIndex(a))) + " + " + WMPGPositionName(WMPGPositionFromIndex(b)),
				DEFAULT_PAIR_POINTS[a][b], -0.1, 0.2,
				"Points de match perdus par journee quand deux titulaires a ces postes sont du meme club (leurs notes montent et baissent ensemble). "
				"Mesure avec --clubtest : gardien + defenseur 0,021, attaquant + attaquant 0,015, gardien + milieu, defenseur + milieu et milieu + attaquant 0,009, le reste ~0.");
			pair.rowLabel = WMPGPositionName(WMPGPositionFromIndex(a));
			pair.columnLabel = WMPGPositionName(WMPGPositionFromIndex(b));
			}
	m_parameters.SetCurrentGroup("Diversification");
	m_parameters.AddInt("candidates.perPosition", "Candidats par poste", 110, 20, 300,
		"Nombre de joueurs consideres par poste (les meilleurs notes et les moins chers).");

	m_parameters.SetCurrentGroup({});
	}

std::string WMPGKnapsackSquadOptimizer::GetDescription() const
	{
	return "Maximise la valeur de l'effectif (titulaires de la formation cible + profondeur de banc) sous le budget, "
		"en respectant l'effectif minimal MPG, puis ameliore la diversification des clubs par echanges successifs.";
	}

WMPGSquadPlan WMPGKnapsackSquadOptimizer::Optimize(const WMPGOptimizerInput& input)
	{
	const WMPGMercatoDataSet& dataSet = input.dataSet;
	const WMPGLeagueContext& league = dataSet.league;

	WMPGSquadPlan plan;
	plan.budget = std::max(0, dataSet.mercato.remainingBudget - m_parameters.GetInt("budget.unspent"));

	// --- Reglages -------------------------------------------------------------
	Settings settings;
	settings.starters = { 1, m_parameters.GetInt("formation.D"), m_parameters.GetInt("formation.M"), m_parameters.GetInt("formation.A") };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		settings.benchFirst[position] = m_parameters.Get(std::string("bench.first.") + PositionKey(position));
	settings.benchOther = m_parameters.Get("bench.other");
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		settings.depth[position] = m_parameters.GetInt(std::string("depth.") + PositionKey(position));
	settings.playableThreshold = m_parameters.Get("depth.minStartProbability");
	settings.keeperRotation = m_parameters.GetBool("gk.rotation");
	// Tournoi : profondeur optionnelle (effectif fixe pour tout le tournoi, mais peu de journees).
	if (dataSet.tournament && !m_parameters.GetBool("depth.inTournament"))
		settings.depth = {};
	// Tournoi : 18 joueurs au plus, sans minimum par poste. Il faut les titulaires de la formation, et deux gardiens
	// (notre choix, pas une regle MPG) : tournoi lance, remplacer un gardien absent coute un joker transfert.
	const bool freeSize = dataSet.tournament && m_parameters.GetBool("tournament.freeSize");
	std::array<int, WMPG_POSITION_COUNT> minimumPlayers = freeSize ? settings.starters : league.minimumPlayers;
	if (freeSize) minimumPlayers[0] = 2;
	const int maximumSquadSize = freeSize ? WMPGTournamentRules::MAXIMUM_SQUAD_SIZE : league.maximumSquadSize;
	settings.clubMaxPlayers = m_parameters.GetInt("club.maxPlayers");
	// Tournoi : la limite par club est celle de l'organisateur (regle, pas preference).
	if (dataSet.tournament)
		settings.clubMaxPlayers = dataSet.tournament->playersByClub > 0 ? dataSet.tournament->playersByClub : 99;
	settings.starterPairPenalty = m_parameters.Get("club.starterPairPenalty");
	for (std::size_t a = 0; a < WMPG_POSITION_COUNT; ++a)
		for (std::size_t b = a; b < WMPG_POSITION_COUNT; ++b)
			if (a != 0 || b != 0)
				settings.pairPoints[a][b] = settings.pairPoints[b][a] = m_parameters.Get(PairKey(a, b));
	for (const WMPGPlayerEvaluation& evaluation : input.evaluations)
		if (evaluation.scorePerPoint > 0.0) { settings.scorePerPoint = evaluation.scorePerPoint; break; }

	const bool useMaximumPrice = m_parameters.GetInt("price.basis") == 1;
	const double gkExponent = m_parameters.Get("gk.reliabilityExponent");
	const std::size_t candidatesPerPosition = static_cast<std::size_t>(m_parameters.GetInt("candidates.perPosition"));
	const bool excludeInjured = m_parameters.GetBool("exclude.injured");
	const bool excludeSuspended = m_parameters.GetBool("exclude.suspended");
	const bool excludeUncertain = m_parameters.GetBool("exclude.uncertain");

	auto isExcluded = [&](const WMPGPlayerProfile& player)
		{
		switch (player.availability)
			{
			case WMPGPlayerAvailability::Injured:
			case WMPGPlayerAvailability::Absent: return excludeInjured;
			case WMPGPlayerAvailability::Suspended: return excludeSuspended;
			case WMPGPlayerAvailability::Uncertain: return excludeUncertain;
			default: return false;
			}
		};

	// --- Candidats par poste ------------------------------------------------
	std::set<std::string> ownedIds;
	std::map<std::string, int> ownedPrices;
	for (const WMPGOwnedPlayer& owned : dataSet.mercato.ownedPlayers)
		{
		ownedIds.insert(owned.playerId);
		ownedPrices[owned.playerId] = owned.pricePaid;
		}

	std::array<std::vector<Candidate>, WMPG_POSITION_COUNT> candidates;

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		std::vector<Candidate> pool;
		std::vector<Candidate> forced;
		std::vector<Candidate> unfit;     // Ecartes seulement par leur statut (blesse, suspendu...).

		for (std::size_t p = 0; p < dataSet.players.size(); ++p)
			{
			const WMPGPlayerProfile& player = dataSet.players[p];
			if (WMPGPositionIndex(player.position) != position) continue;

			const WMPGPlayerEvaluation& evaluation = input.evaluations[p];

			Candidate candidate;
			candidate.playerIndex = p;
			candidate.effectiveScore = evaluation.score;
			candidate.evaluation = &evaluation;
			candidate.playable = evaluation.startProbability >= settings.playableThreshold;

			// Evaluateur pondere (note sans P(jouer)) : un gardien remplacant ne rapporte rien, note x P^exposant.
			if (player.position == WMPGPlayerPosition::Goalkeeper && !evaluation.positionNeutral)
				candidate.effectiveScore *= std::pow(std::clamp(evaluation.startProbability, 0.0, 1.0), gkExponent);

			// Bonus de defense de la formation cible : +0,5 (4 defenseurs) ou +1 (5) sur la note des titulaires,
			// converti en note : bonus x defense.bonusValue (points de match) x note par point x P(jouer).
			if (player.position == WMPGPlayerPosition::Defender && settings.scorePerPoint > 0.0 && settings.starters[1] >= 4)
				candidate.effectiveScore += settings.scorePerPoint * std::clamp(evaluation.startProbability, 0.0, 1.0)
					* m_parameters.Get("defense.bonusValue") * (settings.starters[1] >= 5 ? 1.0 : 0.5);

			if (ownedIds.contains(player.id))
				{
				candidate.owned = true;
				candidate.cost = 0;
				forced.push_back(candidate);
				continue;
				}

			if (!input.available[p] || !input.bids[p].affordable)
				continue;

			candidate.cost = useMaximumPrice ? input.bids[p].maximum : input.bids[p].target;
			(isExcluded(player) ? unfit : pool).push_back(candidate);
			}

		// Tournoi : l'effectif minimal est obligatoire, meme si les regles (age, cote, clubs...) laissent moins de
		// joueurs aptes que de places. Les places manquantes vont aux meilleurs des joueurs ecartes par leur statut.
		if (dataSet.tournament)
			{
			const int missing = minimumPlayers[position] - static_cast<int>(pool.size() + forced.size());
			std::sort(unfit.begin(), unfit.end(), [](const Candidate& a, const Candidate& b)
				{
				return a.effectiveScore != b.effectiveScore ? a.effectiveScore > b.effectiveScore : a.cost < b.cost;
				});
			std::string names;
			for (int i = 0; i < missing && i < static_cast<int>(unfit.size()); ++i)
				{
				const WMPGPlayerProfile& player = dataSet.players[unfit[i].playerIndex];
				names += (names.empty() ? "" : ", ") + player.GetDisplayName() + " (" + WMPGAvailabilityName(player.availability) + ")";
				pool.push_back(unfit[i]);
				}
			if (!names.empty())
				plan.messages.push_back(std::string(WMPGPositionName(WMPGPositionFromIndex(position))) + " : pas assez de joueurs aptes eligibles, effectif complete avec " + names + ".");
			if (missing > static_cast<int>(unfit.size()))
				plan.messages.push_back(std::string(WMPGPositionName(WMPGPositionFromIndex(position))) + " : " + std::to_string(pool.size() + forced.size())
					+ " joueur(s) eligible(s) pour " + std::to_string(minimumPlayers[position]) + " places obligatoires.");
			}

		// Meilleures notes + joueurs les moins chers (pour pouvoir completer l'effectif).
		std::sort(pool.begin(), pool.end(), [](const Candidate& a, const Candidate& b) { return a.effectiveScore > b.effectiveScore; });

		std::vector<Candidate> selected(pool.begin(), pool.begin() + std::min(pool.size(), candidatesPerPosition));

		std::vector<Candidate> cheapest = pool;
		std::sort(cheapest.begin(), cheapest.end(), [](const Candidate& a, const Candidate& b)
			{
			return a.cost != b.cost ? a.cost < b.cost : a.effectiveScore > b.effectiveScore;
			});

		std::set<std::size_t> already;
		for (const Candidate& candidate : selected) already.insert(candidate.playerIndex);

		for (std::size_t i = 0; i < cheapest.size() && i < 25; ++i)
			if (already.insert(cheapest[i].playerIndex).second)
				selected.push_back(cheapest[i]);

		// Les jouables les moins chers : de quoi remplir la profondeur sans fantomes.
		for (std::size_t i = 0, added = 0; i < cheapest.size() && added < 25; ++i)
			if (cheapest[i].playable && !already.contains(cheapest[i].playerIndex))
				{
				already.insert(cheapest[i].playerIndex);
				selected.push_back(cheapest[i]);
				added++;
				}

		selected.insert(selected.end(), forced.begin(), forced.end());

		std::sort(selected.begin(), selected.end(), [](const Candidate& a, const Candidate& b) { return a.effectiveScore > b.effectiveScore; });

		candidates[position] = std::move(selected);

		settings.minimum[position] = std::max(minimumPlayers[position], static_cast<int>(forced.size()));
		settings.maximum[position] = std::max(settings.minimum[position], league.PositionMaximum(position, m_parameters.GetInt(std::string("squad.max.") + PositionKey(position))));
		if (dataSet.tournament)
			{
			if (!freeSize) settings.maximum[position] = settings.minimum[position];
			// Joueurs jouables trop rares parmi les eligibles : la profondeur demandee se limite a ceux qui existent.
			const int wanted = settings.Need(position);
			settings.playableLimit[position] = static_cast<int>(std::count_if(candidates[position].begin(), candidates[position].end(), [](const Candidate& candidate) { return candidate.playable; }));
			if (settings.Need(position) < wanted)
				plan.messages.push_back(std::string(WMPGPositionName(WMPGPositionFromIndex(position))) + " : " + std::to_string(settings.playableLimit[position])
					+ " joueur(s) jouable(s) eligible(s) pour " + std::to_string(wanted) + " demandes, profondeur reduite.");
			}
		settings.positionWeight[position] = m_parameters.Get(std::string("weight.") + PositionKey(position));
		if (!candidates[position].empty() && input.evaluations[candidates[position].front().playerIndex].positionNeutral)
			settings.positionWeight[position] = 1.0;
		settings.budgetCap[position] = static_cast<int>(std::floor(plan.budget * m_parameters.Get(std::string("budget.maxShare.") + PositionKey(position))));
		if (const int maxCredits = m_parameters.GetInt(std::string("budget.maxCredits.") + PositionKey(position)); maxCredits > 0)
			settings.budgetCap[position] = (std::min)(settings.budgetCap[position], maxCredits);
		}

	// --- 1. Programmation dynamique par poste ------------------------------
	// bestByBudget[poste][e][b] : meilleure valeur du poste pour exactement b credits, avec minimum + e joueurs
	// (e = joueurs au-dela du minimum du poste) et le besoin de profondeur atteint ; b plafonne par la part de
	// budget et la mise maximale de la ligne. Sans limite d'effectif total active, une seule tranche e = 0
	// garde le meilleur nombre de joueurs du poste.
	//
	// Limite d'effectif (option de ligue "Limiter les effectifs") : si la somme des maximums par poste depasse
	// l'effectif total autorise, la combinaison des postes suit aussi le nombre de joueurs au-dela des minimums
	// (slack = effectif maximal - somme des minimums).
	int minimumTotal = 0, maximumTotal = 0;
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		minimumTotal += settings.minimum[position];
		maximumTotal += settings.maximum[position];
		}
	const bool countLimited = (freeSize || !dataSet.tournament) && maximumTotal > maximumSquadSize;
	if (countLimited && minimumTotal > maximumSquadSize)
		{
		plan.feasible = false;
		plan.messages.push_back("Effectif deja trop grand pour la limite de la ligue (" + std::to_string(maximumSquadSize) + " joueurs max).");
		return plan;
		}
	const int slack = countLimited ? maximumSquadSize - minimumTotal : 0;
	const int slots = slack + 1;
	const std::size_t row = static_cast<std::size_t>(plan.budget) + 1;

	std::array<PositionTable, WMPG_POSITION_COUNT> tables;
	std::array<std::vector<double>, WMPG_POSITION_COUNT> bestByBudget;   // [e][b]
	std::array<std::vector<int>, WMPG_POSITION_COUNT> bestCountByBudget; // [e][b]

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		const int maxBudget = std::min(plan.budget, settings.budgetCap[position]);
		tables[position] = SolvePosition(candidates[position], position, settings.maximum[position], settings.Need(position), maxBudget, settings);

		bestByBudget[position].assign(slots * row, NEG_INFINITY);
		bestCountByBudget[position].assign(slots * row, -1);

		for (int b = 0; b <= maxBudget; ++b)
			for (int k = settings.minimum[position]; k <= settings.maximum[position]; ++k)
				{
				const int extra = countLimited ? k - settings.minimum[position] : 0;
				if (extra >= slots) break;

				const double value = tables[position].At(k, settings.Need(position), b);
				const std::size_t cell = extra * row + b;

				if (value > bestByBudget[position][cell])
					{
					bestByBudget[position][cell] = value;
					bestCountByBudget[position][cell] = k;
					}
				}
		}

	// Gardiens : paires evaluees journee par journee (remplace la programmation dynamique pour 2 gardiens).
	std::vector<std::pair<int, int>> keeperPairs(plan.budget + 1, { -1, -1 });
	{
	const std::vector<Candidate>& keepers = candidates[0];
	int forcedKeepers = 0;
	for (const Candidate& keeper : keepers) if (keeper.owned) forcedKeepers++;

	const int pairExtra = countLimited ? 2 - settings.minimum[0] : 0;
	const bool usable = settings.keeperRotation && settings.minimum[0] <= 2 && settings.maximum[0] >= 2 && forcedKeepers <= 2 && pairExtra < slots
		&& std::all_of(keepers.begin(), keepers.end(), [](const Candidate& keeper) { return HasGameweekScores(keeper); });

	if (usable)
		{
		const int maxBudget = std::min(plan.budget, settings.budgetCap[0]);
		std::vector<double> pairBest(plan.budget + 1, NEG_INFINITY);

		for (std::size_t a = 0; a < keepers.size(); ++a)
			for (std::size_t b = a + 1; b < keepers.size(); ++b)
				{
				const int owned = (keepers[a].owned ? 1 : 0) + (keepers[b].owned ? 1 : 0);
				if (owned != forcedKeepers) continue;
				if ((keepers[a].playable ? 1 : 0) + (keepers[b].playable ? 1 : 0) < std::min(2, settings.Need(0))) continue;

				const int cost = keepers[a].cost + keepers[b].cost;
				if (cost > maxBudget) continue;

				const double value = KeeperPairValue(keepers[a], keepers[b]) * settings.positionWeight[0];
				if (value > pairBest[cost])
					{
					pairBest[cost] = value;
					keeperPairs[cost] = { static_cast<int>(a), static_cast<int>(b) };
					}
				}

		// Deux gardiens exactement (minimum MPG en ligue, impose aussi en tournoi).
		std::fill(bestByBudget[0].begin(), bestByBudget[0].end(), NEG_INFINITY);
		std::fill(bestCountByBudget[0].begin(), bestCountByBudget[0].end(), -1);
		for (int b = 0; b <= plan.budget; ++b)
			{
			const std::size_t cell = pairExtra * row + b;
			bestByBudget[0][cell] = pairBest[b];
			bestCountByBudget[0][cell] = pairBest[b] == NEG_INFINITY ? -1 : 2;
			}
		}
	}

	// --- 2. Combinaison des postes sous le budget ---------------------------
	// Sac a dos par groupes : combined[e][t] = meilleure valeur des postes deja traites pour exactement t credits
	// et e joueurs au-dela des minimums ; pour chaque poste, on essaie chaque depense et chaque nombre de joueurs
	// possibles. spentChoice / extraChoice gardent le choix retenu pour reconstruire l'effectif du dernier poste
	// au premier.
	std::vector<double> combined(slots * row, NEG_INFINITY);
	combined[0] = 0.0;
	std::array<std::vector<int>, WMPG_POSITION_COUNT> spentChoice;
	std::array<std::vector<int>, WMPG_POSITION_COUNT> extraChoice;

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		std::vector<double> next(slots * row, NEG_INFINITY);
		spentChoice[position].assign(slots * row, -1);
		extraChoice[position].assign(slots * row, -1);

		for (int used = 0; used < slots; ++used)
			for (int total = 0; total <= plan.budget; ++total)
				{
				const double base = combined[used * row + total];
				if (base == NEG_INFINITY) continue;

				for (int extra = 0; used + extra < slots; ++extra)
					for (int spent = 0; spent + total <= plan.budget; ++spent)
						{
						const double value = bestByBudget[position][extra * row + spent];
						if (value == NEG_INFINITY) continue;

						const std::size_t cell = (used + extra) * row + total + spent;
						if (base + value > next[cell])
							{
							next[cell] = base + value;
							spentChoice[position][cell] = spent;
							extraChoice[position][cell] = extra;
							}
						}
				}

		combined = std::move(next);
		}

	int bestTotal = -1, bestUsed = 0;
	for (int used = 0; used < slots; ++used)
		for (int total = 0; total <= plan.budget; ++total)
			{
			const double value = combined[used * row + total];
			if (value != NEG_INFINITY && (bestTotal < 0 || value > combined[bestUsed * row + bestTotal]))
				{
				bestTotal = total;
				bestUsed = used;
				}
			}

	if (bestTotal < 0)
		{
		plan.feasible = false;
		plan.messages.push_back("Aucun effectif ne respecte les contraintes (budget, effectif minimal, profondeur, parts de budget par poste"
			+ std::string(countLimited ? ", effectif maximal de la ligue" : "") + "). Essayez d'augmenter les parts de budget max ou de reduire les effectifs max.");
		return plan;
		}

	// Reconstruction.
	std::array<std::vector<const Candidate*>, WMPG_POSITION_COUNT> squad;

	int remaining = bestTotal;
	int remainingExtra = bestUsed;
	for (std::size_t position = WMPG_POSITION_COUNT; position-- > 0;)
		{
		const std::size_t cell = remainingExtra * row + remaining;
		const int spent = spentChoice[position][cell];
		const int extra = extraChoice[position][cell];
		const int count = bestCountByBudget[position][extra * row + spent];

		if (position == 0 && keeperPairs[spent].first >= 0 && count == 2)
			{
			squad[0].push_back(&candidates[0][keeperPairs[spent].first]);
			squad[0].push_back(&candidates[0][keeperPairs[spent].second]);
			}
		else
			for (const std::size_t item : Reconstruct(tables[position], candidates[position], count, settings.Need(position), spent))
				squad[position].push_back(&candidates[position][item]);

		remaining -= spent;
		remainingExtra -= extra;
		}

	// --- 3. Recherche locale : diversification des clubs --------------------
	// La programmation dynamique ignore les clubs. On ameliore ensuite l'objectif complet (valeur des postes
	// - depassement de la limite par club x 1000 - cout des paires de titulaires du meme club) par le
	// meilleur echange 1 pour 1 qui respecte budget, plafond du poste et profondeur, jusqu'a 200 fois.
	auto sortSquad = [](std::vector<const Candidate*>& players)
		{
		std::sort(players.begin(), players.end(), [](const Candidate* a, const Candidate* b) { return a->effectiveScore > b->effectiveScore; });
		};

	auto totalCost = [&]()
		{
		int cost = 0;
		for (const auto& players : squad) for (const Candidate* candidate : players) cost += candidate->cost;
		return cost;
		};

	auto positionCost = [&](std::size_t position)
		{
		int cost = 0;
		for (const Candidate* candidate : squad[position]) cost += candidate->cost;
		return cost;
		};

	// Les milliers de reconstructions de mercato reutilisent les memes clubs
	// pendant les echanges. Index lexicographique pour garder l'ordre des sommes.
	std::map<std::string,std::size_t> clubs;
	for (const auto& list : candidates)
		for (const auto& player : list) clubs.try_emplace(dataSet.players[player.playerIndex].clubId,0);
	std::size_t clubNumber=0;
	for (auto& entry : clubs) entry.second=clubNumber++;
	std::vector<std::size_t> clubIndex(dataSet.players.size());
	for (const auto& list : candidates)
		for (const auto& player : list) clubIndex[player.playerIndex]=clubs.at(dataSet.players[player.playerIndex].clubId);
	using ClubLines = std::array<int,WMPG_POSITION_COUNT>;
	std::vector<int> clubPlayers(clubs.size());
	std::vector<ClubLines> clubStarters(clubs.size());
	auto objective = [&]()
		{
		double value = 0.0;
		std::fill(clubPlayers.begin(),clubPlayers.end(),0);
		std::fill(clubStarters.begin(),clubStarters.end(),ClubLines{});

		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			sortSquad(squad[position]);
			value += PositionValue(squad[position], position, settings);

			for (std::size_t rank = 0; rank < squad[position].size(); ++rank)
				{
				const auto clubId = clubIndex[squad[position][rank]->playerIndex];
				clubPlayers[clubId]++;
				if (static_cast<int>(rank) < settings.starters[position]) clubStarters[clubId][position]++;
				}
			}

		for (int count : clubPlayers)
			if (count > settings.clubMaxPlayers)
				value -= CLUB_LIMIT_PENALTY * (count - settings.clubMaxPlayers);

		for (const auto& counts : clubStarters)
			{
			int total = 0;
			for (const int count : counts) total += count;

			if (total < 2) continue;
			if (settings.scorePerPoint <= 0.0)
				{
				value -= settings.starterPairPenalty * total * (total - 1) / 2.0;
				continue;
				}

			// Paires de titulaires du meme club, cout selon les postes.
			double points = 0.0;
			for (std::size_t a = 0; a < WMPG_POSITION_COUNT; ++a)
				for (std::size_t b = a; b < WMPG_POSITION_COUNT; ++b)
					points += settings.pairPoints[a][b] * (a == b ? counts[a] * (counts[a] - 1) / 2.0 : counts[a] * counts[b]);
			value -= settings.scorePerPoint * points;
			}

		return value;
		};

	double currentObjective = objective();

	for (int iteration = 0; iteration < 200; ++iteration)
		{
		double bestObjective = currentObjective + 1e-6;
		std::size_t bestPosition = 0;
		std::size_t bestSlot = 0;
		const Candidate* bestReplacement = nullptr;

		const int currentCost = totalCost();

		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			std::set<std::size_t> inSquad;
			for (const Candidate* candidate : squad[position]) inSquad.insert(candidate->playerIndex);

			const int currentPositionCost = positionCost(position);

			// objective() retrie le poste : on travaille sur une copie de reference.
			const std::vector<const Candidate*> reference = squad[position];

			for (std::size_t slot = 0; slot < reference.size(); ++slot)
				{
				const Candidate* out = reference[slot];
				if (out->owned) continue;

				for (const Candidate& in : candidates[position])
					{
					if (in.owned || inSquad.contains(in.playerIndex)) continue;

					const int delta = in.cost - out->cost;
					if (currentCost + delta > plan.budget) continue;
					if (currentPositionCost + delta > settings.budgetCap[position]) continue;

					if (out->playable && !in.playable)
						{
						int playable = 0;
						for (const Candidate* candidate : reference) if (candidate->playable) playable++;
						if (playable - 1 < settings.Need(position)) continue;
						}

					squad[position] = reference;
					squad[position][slot] = &in;
					const double value = objective();

					if (value > bestObjective)
						{
						bestObjective = value;
						bestPosition = position;
						bestSlot = slot;
						bestReplacement = &in;
						}
					}
				}

			squad[position] = reference;
			}

		if (bestReplacement == nullptr)
			break;

		squad[bestPosition][bestSlot] = bestReplacement;
		currentObjective = objective();
		}

	// --- Resultat --------------------------------------------------------------
	plan.feasible = true;
	plan.objective = objective();

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		sortSquad(squad[position]);
		plan.counts[position] = static_cast<int>(squad[position].size());

		for (std::size_t rank = 0; rank < squad[position].size(); ++rank)
			{
			const Candidate* candidate = squad[position][rank];
			const WMPGPlayerProfile& player = dataSet.players[candidate->playerIndex];

			WMPGSquadPick pick;
			pick.playerIndex = candidate->playerIndex;
			pick.owned = candidate->owned;
			pick.price = candidate->owned ? ownedPrices[player.id] : candidate->cost;
			pick.starter = static_cast<int>(rank) < settings.starters[position];
			pick.value = candidate->effectiveScore * settings.positionWeight[position] * settings.SlotWeight(position, static_cast<int>(rank));

			if (!candidate->owned)
				{
				plan.totalCost += candidate->cost;
				plan.spentByPosition[position] += candidate->cost;
				}

			if (pick.starter)
				plan.expectedStarterGoals += input.evaluations[candidate->playerIndex].expectedGoals;

			plan.picks.push_back(pick);
			}
		}

	std::map<std::string, int> clubCounts;
	for (const WMPGSquadPick& pick : plan.picks) clubCounts[dataSet.players[pick.playerIndex].clubId]++;

	for (const auto& [club, count] : clubCounts)
		if (count > settings.clubMaxPlayers)
			plan.messages.push_back("Limite de joueurs par club depassee pour " + dataSet.GetClubName(club) + " (joueurs deja possedes ?).");

	return plan;
	}
