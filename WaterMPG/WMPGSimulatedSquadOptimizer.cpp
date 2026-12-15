#include "WMPGSimulatedSquadOptimizer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace
	{
	struct Variant
		{
		const char* label;
		int defenders;
		int midfielders;
		int attackers;
		};

	// Formations classiques, puis effectifs polyvalents : titulaires valorises pour deux formations a la fois.
	const Variant VARIANTS[] =
		{
			{ "3-4-3", 3, 4, 3 },
			{ "3-5-2", 3, 5, 2 },
			{ "4-3-3", 4, 3, 3 },
			{ "4-4-2", 4, 4, 2 },
			{ "4-5-1", 4, 5, 1 },
			{ "5-3-2", 5, 3, 2 },
			{ "5-4-1", 5, 4, 1 },
			{ "polyvalent 3-4-3 / 5-3-2", 5, 4, 3 },
			{ "polyvalent 3-4-3 / 4-3-3", 4, 4, 3 },
			{ "polyvalent 4-3-3 / 5-3-2", 5, 3, 3 },
		};

	struct Candidate
		{
		std::string label;
		const Variant* variant = nullptr;
		WMPGSquadPlan plan;
		std::vector<std::string> ids;       // Tries : detection des doublons.
		double points = 0.0;
		double matches = 0.0;

		double Average() const { return matches > 0 ? points / matches : 0.0; }
		};

	std::string Format(const char* format, auto... values)
		{
		char buffer[1024];
		std::snprintf(buffer, sizeof(buffer), format, values...);
		return buffer;
		}

	int MarketPrice(const WMPGPlayerProfile& player, const WMPGBidRange& bid)
		{
		return std::max({ 1, player.quotation, static_cast<int>(std::lround(bid.marketEstimate)) });
		}
	}

WMPGSimulatedSquadOptimizer::WMPGSimulatedSquadOptimizer(WMPGSquadOptimizer& baseOptimizer, WMPGLineupOptimizer& lineupOptimizer)
	: m_baseOptimizer(baseOptimizer), m_lineupOptimizer(lineupOptimizer)
	{
	m_parameters.SetCurrentGroup("Simulation des candidats");
	m_parameters.AddInt("gameweeks", "Journees simulees", 6, 1, 10, "Premieres journees de la periode jouees par chaque effectif candidat.");
	m_parameters.AddInt("simulations", "Simulations par match", 800, 100, 5000, "Scenarios joues pour chaque match d'un candidat contre un effectif de reference.");
	m_parameters.AddInt("side", "Terrain simule", 0, 0, 2,
		"0 : calendrier MPG reel s'il est connu, sinon domicile et exterieur alternes (a parts egales). 1 : toujours a domicile. 2 : toujours a l'exterieur. "
		"A domicile, notre defense gagne les egalites de note ; a l'exterieur, c'est l'attaquant adverse (ligue aller-retour).");
	m_parameters.AddBool("hybrids", "Effectifs polyvalents", true, "Ajoute des candidats valorises pour deux formations (ex : 3-4-3 et 5-3-2).");

	m_parameters.SetCurrentGroup("Shortlist et mises");
	m_parameters.AddBool("shortlist.enabled", "Shortlist puis mises", true,
		"Ligues : 1) shortlist par poste au prix de marche estime, 2) effectif pioche dans la shortlist, 3) mise de chaque cible selon ce qu'on perd si elle nous echappe.");
	m_parameters.AddFloat("shortlist.tolerance", "Tolerance de la shortlist", 0.10, 0.0, 0.5,
		"Un joueur jouable reste dans la shortlist si sa note atteint (1 - tolerance) x la meilleure note disponible au meme prix de marche ou moins.");
	m_parameters.AddFloat("bids.reserve", "Reserve pour les surencheres", 0.08, 0.0, 0.3,
		"Part du budget non engagee au prix de marche : elle finance les surencheres sur les cibles difficiles a remplacer.");
	m_parameters.AddFloat("bids.lossShare", "Part de la perte misee", 0.5, 0.0, 1.0,
		"Mise = prix de marche + cette part de la perte (en credits) si le joueur nous echappe. La mise maximale ajoute la perte entiere.");
	}

WMPGSimulatedSquadOptimizer::SimulationResult WMPGSimulatedSquadOptimizer::Simulate(const WMPGMercatoDataSet& dataSet, const std::vector<std::string>& squad,
	const std::vector<Reference>& references, Side side, int gameweeks, int simulations)
	{
	// Terrain de chaque journee simulee, avec son poids.
	struct Match { int gameweek; bool home; double weight; };
	std::vector<Match> matches;
	for (int g = 0; g < gameweeks; ++g)
		{
		const int gameweek = dataSet.league.firstGameweek + g;
		if (side == Side::Home || side == Side::Away)
			{
			matches.push_back({ gameweek, side == Side::Home, 1.0 });
			continue;
			}
		if (const auto known = dataSet.league.homeByGameweek.find(gameweek); known != dataSet.league.homeByGameweek.end())
			matches.push_back({ gameweek, known->second, 1.0 });
		else if (g % 2 == 1 || g + 1 < gameweeks)
			matches.push_back({ gameweek, g % 2 == 0, 1.0 });
		else
			{
			// Derniere journee d'un nombre impair : moitie domicile, moitie exterieur.
			matches.push_back({ gameweek, true, 0.5 });
			matches.push_back({ gameweek, false, 0.5 });
			}
		}

	// Tournoi : elimination directe sur terrain neutre. Aller simple : l'attaquant gagne les egalites des deux cotes.
	const bool tournament = dataSet.tournament.has_value();
	const WMPGTieBreak tieBreak = tournament || dataSet.league.oneWay ? WMPGTieBreak::Attacker : WMPGTieBreak::Home;

	SimulationResult result;
	for (const Reference& reference : references)
		for (const Match& match : matches)
			{
			WMPGMatchDay day;
			day.phase = WMPGLeaguePhase::Preparation;
			day.myTeamId = "candidat";
			day.opponentTeamId = "reference";
			day.realGameweek = match.gameweek;
			day.home = match.home;
			day.tournament = tournament;
			day.tieBreak = tieBreak;

			WMPGCoachTeam me;
			me.id = day.myTeamId;
			me.name = "Candidat";
			me.squad = squad;
			WMPGCoachTeam opponent;
			opponent.id = day.opponentTeamId;
			opponent.name = "Reference";
			opponent.squad = reference.ids;
			day.teams[me.id] = std::move(me);
			day.teams[opponent.id] = std::move(opponent);

			WMPGLineupInput lineupInput{ dataSet, day, nullptr };
			lineupInput.quick = true;
			lineupInput.simulations = simulations;
			const WMPGLineupPlan lineup = m_lineupOptimizer.Optimize(lineupInput);
			if (!lineup.valid) continue;

			result.points += match.weight * lineup.evaluation.expectedPoints;
			result.matches += match.weight;
			}
	return result;
	}

std::string WMPGSimulatedSquadOptimizer::GetDescription() const
	{
	return "Construit un effectif par formation (et des effectifs polyvalents) avec l'optimiseur de base, puis les departage "
		"en simulant des matchs contre des effectifs de reference : formation, remplacements et capitaine choisis a chaque journee.";
	}

WMPGSquadPlan WMPGSimulatedSquadOptimizer::Optimize(const WMPGOptimizerInput& input)
	{
	const auto start = std::chrono::steady_clock::now();
	const WMPGMercatoDataSet& dataSet = input.dataSet;

	// --- 1. Candidats ---------------------------------------------------------
	// Reglages de l'optimiseur de base recopies : on ne modifie jamais ceux affiches dans l'interface.
	WMPGParameterSet& base = m_generator.GetParameters();
	for (const WMPGParameter& parameter : m_baseOptimizer.GetParameters().GetParameters())
		base.Set(parameter.id, parameter.value);
	const std::map<std::string, double> saved =
		{
			{ "formation.D", base.Get("formation.D") },
			{ "formation.M", base.Get("formation.M") },
			{ "formation.A", base.Get("formation.A") },
			{ "budget.maxShare.D", base.Get("budget.maxShare.D") },
			{ "budget.unspent", base.Get("budget.unspent") },
		};

	// --- 0. Shortlist (ligues) : joueurs efficaces a leur prix de marche ----------
	const bool useShortlist = m_parameters.GetBool("shortlist.enabled") && !dataSet.tournament.has_value();
	std::vector<WMPGBidRange> marketBids = input.bids;
	std::array<std::vector<std::size_t>, WMPG_POSITION_COUNT> shortlist;

	if (useShortlist)
		{
		const double tolerance = m_parameters.Get("shortlist.tolerance");
		const double playable = base.Get("depth.minStartProbability");

		std::array<std::vector<std::size_t>, WMPG_POSITION_COUNT> pool;
		for (std::size_t p = 0; p < dataSet.players.size(); ++p)
			if (input.available[p] && input.bids[p].affordable)
				pool[WMPGPositionIndex(dataSet.players[p].position)].push_back(p);

		std::set<std::size_t> kept;
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			auto& players = pool[position];
			std::sort(players.begin(), players.end(), [&](std::size_t a, std::size_t b)
				{
				const int priceA = MarketPrice(dataSet.players[a], input.bids[a]);
				const int priceB = MarketPrice(dataSet.players[b], input.bids[b]);
				return priceA != priceB ? priceA < priceB : input.evaluations[a].score > input.evaluations[b].score;
				});

			// Meilleure note obtenable pour un prix de marche donne ou moins (joueurs jouables).
			double frontier = -1e18;
			std::size_t index = 0;
			while (index < players.size())
				{
				const int price = MarketPrice(dataSet.players[players[index]], input.bids[players[index]]);
				std::size_t end = index;
				while (end < players.size() && MarketPrice(dataSet.players[players[end]], input.bids[players[end]]) == price)
					{
					if (input.evaluations[players[end]].startProbability >= playable)
						frontier = std::max(frontier, input.evaluations[players[end]].score);
					end++;
					}

				for (std::size_t i = index; i < end; ++i)
					{
					const WMPGPlayerEvaluation& evaluation = input.evaluations[players[i]];
					if (evaluation.startProbability >= playable && evaluation.score > 0.0 && evaluation.score >= frontier - tolerance * std::abs(frontier))
						{
						shortlist[position].push_back(players[i]);
						kept.insert(players[i]);
						}
					}
				index = end;
				}

			// Bouche-trous : les moins chers, pour completer l'effectif minimal.
			for (std::size_t i = 0; i < players.size() && i < 4; ++i)
				kept.insert(players[i]);

			std::sort(shortlist[position].begin(), shortlist[position].end(), [&](std::size_t a, std::size_t b)
				{
				return input.evaluations[a].score > input.evaluations[b].score;
				});
			}

		for (std::size_t p = 0; p < marketBids.size(); ++p)
			{
			if (!kept.contains(p))
				{
				marketBids[p].affordable = false;
				continue;
				}
			marketBids[p].target = marketBids[p].maximum = MarketPrice(dataSet.players[p], input.bids[p]);
			}

		// Reserve : une part du budget n'est pas engagee au prix de marche.
		base.Set("budget.unspent", base.Get("budget.unspent") + std::lround(m_parameters.Get("bids.reserve") * dataSet.mercato.remainingBudget));
		}

	const WMPGOptimizerInput marketInput{ dataSet, input.evaluations, marketBids, input.available };

	std::vector<Candidate> candidates;
	for (const Variant& variant : VARIANTS)
		{
		const bool hybrid = variant.defenders + variant.midfielders + variant.attackers > 10;
		if (hybrid && !m_parameters.GetBool("hybrids")) continue;

		base.Set("formation.D", variant.defenders);
		base.Set("formation.M", variant.midfielders);
		base.Set("formation.A", variant.attackers);
		// Une defense a 4 ou 5 titulaires a besoin de plus de budget que la part prevue pour 3.
		base.Set("budget.maxShare.D", std::min(1.0, saved.at("budget.maxShare.D") * variant.defenders / 3.0));

		WMPGSquadPlan plan = m_generator.Optimize(marketInput);
		if (!plan.feasible) continue;

		std::vector<std::string> ids;
		for (const WMPGSquadPick& pick : plan.picks)
			ids.push_back(dataSet.players[pick.playerIndex].id);
		std::sort(ids.begin(), ids.end());

		const auto duplicate = std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& c) { return c.ids == ids; });
		if (duplicate != candidates.end())
			{
			duplicate->label += std::string(", ") + variant.label;
			continue;
			}

		candidates.push_back({ variant.label, &variant, std::move(plan), std::move(ids) });
		}

	if (candidates.empty())
		{
		WMPGSquadPlan plan;
		plan.messages.push_back("Aucun effectif candidat ne respecte les contraintes.");
		return plan;
		}

	// --- 2. Effectifs de reference : les familles 3-4-3, 4-3-3 et 5-3-2 ----------
	std::vector<const Candidate*> references;
	for (const char* family : { "3-4-3", "4-3-3", "5-3-2" })
		for (const Candidate& candidate : candidates)
			if (candidate.label.find(family) != std::string::npos && candidate.label.find("polyvalent") != 0
				&& std::find(references.begin(), references.end(), &candidate) == references.end())
				{
				references.push_back(&candidate);
				break;
				}
	if (references.empty())
		references.push_back(&candidates.front());

	// --- 3. Matchs simules ----------------------------------------------------
	const int gameweeks = std::min(m_parameters.GetInt("gameweeks"), std::max(1, dataSet.league.GameweekCount()));
	const int simulations = m_parameters.GetInt("simulations");

	const Side side = static_cast<Side>(m_parameters.GetInt("side"));

	// Avant le tri : les pointeurs de reference designent des elements du tableau.
	std::string referenceLabels;
	m_lastReferences.clear();
	for (const Candidate* reference : references)
		{
		referenceLabels += (referenceLabels.empty() ? "" : ", ") + reference->label;
		m_lastReferences.push_back({ reference->label, reference->ids });
		}

	for (Candidate& candidate : candidates)
		{
		const SimulationResult result = Simulate(dataSet, candidate.ids, m_lastReferences, side, gameweeks, simulations);
		candidate.points = result.points;
		candidate.matches = result.matches;
		}

	std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Average() > b.Average(); });

	// Bruit de simulation : ecart-type d'un match MPG ~1,3 point, sur simulations x matchs tirages.
	const double noise = 2.0 * 1.3 * std::sqrt(2.0 / std::max(1.0, simulations * std::max(1.0, candidates.front().matches)));

	// --- Mises (ligues) : prix de marche + part de la perte si la cible nous echappe ---------
	// Calculees pour chaque candidat, pour pouvoir afficher l'effectif et les mises de chacun.
	std::vector<std::string> capNotes, winnerCapNotes;
	auto applyBids = [&](WMPGSquadPlan& target, const Variant& variant) -> std::pair<double, double>
		{
		base.Set("formation.D", variant.defenders);
		base.Set("formation.M", variant.midfielders);
		base.Set("formation.A", variant.attackers);
		base.Set("budget.maxShare.D", std::min(1.0, saved.at("budget.maxShare.D") * variant.defenders / 3.0));

		const double reference = m_generator.Optimize(marketInput).objective;

		// Valeur d'un credit : objectif perdu avec 10 % de budget en moins.
		const double unspent = base.Get("budget.unspent");
		const int cut = std::max(1, static_cast<int>(dataSet.mercato.remainingBudget / 10));
		base.Set("budget.unspent", unspent + cut);
		const WMPGSquadPlan poorer = m_generator.Optimize(marketInput);
		base.Set("budget.unspent", unspent);
		const double perCredit = poorer.feasible && reference > poorer.objective ? (reference - poorer.objective) / cut : 0.0;

		std::set<std::size_t> inSquad;
		for (const WMPGSquadPick& pick : target.picks) inSquad.insert(pick.playerIndex);

		// Perte si chaque cible nous echappe : l'effectif est reconstruit sans elle.
		double extraTotal = 0.0;
		for (WMPGSquadPick& pick : target.picks)
			{
			if (pick.owned) continue;
			pick.market = pick.price;

			std::vector<WMPGBidRange> without = marketBids;
			without[pick.playerIndex].affordable = false;
			const WMPGSquadPlan replanned = m_generator.Optimize({ dataSet, input.evaluations, without, input.available });

			// Irremplacable (effectif impossible sans elle, par ex. sous un plafond de ligne) : traite plus bas.
			const double lost = std::max(0.0, reference - replanned.objective);
			pick.lossCredits = !replanned.feasible ? -1.0 : perCredit > 0.0 ? lost / perCredit : 0.0;

			// Repli : le meilleur nouveau joueur du meme poste.
			const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
			double best = -1e18;
			for (const WMPGSquadPick& other : replanned.picks)
				if (!inSquad.contains(other.playerIndex) && WMPGPositionIndex(dataSet.players[other.playerIndex].position) == position
					&& input.evaluations[other.playerIndex].score > best)
					{
					best = input.evaluations[other.playerIndex].score;
					pick.fallback = other.playerIndex;
					}

			}

		// Cible irremplacable : autant que la cible remplacable la plus precieuse (sa perte totale, l'objectif entier,
		// ecraserait sinon toutes les surencheres).
		double maxLoss = 0.0;
		for (const WMPGSquadPick& pick : target.picks) if (!pick.owned) maxLoss = std::max(maxLoss, pick.lossCredits);
		for (WMPGSquadPick& pick : target.picks)
			if (!pick.owned)
				{
				if (pick.lossCredits < 0.0) pick.lossCredits = maxLoss;
				extraTotal += m_parameters.Get("bids.lossShare") * pick.lossCredits;
				}

		// Surencheres financees par le budget non engage (reserve comprise).
		const int reserve = static_cast<int>(std::lround(unspent - saved.at("budget.unspent")));
		const int available = std::max(0, target.budget + reserve - target.totalCost);
		const double scale = extraTotal > available ? available / extraTotal : 1.0;

		// Plafond des nouvelles mises par ligne (surencheres comprises) : le prix de marche le respecte deja
		// (l'optimiseur de base l'applique), les surencheres de la ligne sont reduites pour tenir dessous.
		std::array<int, WMPG_POSITION_COUNT> lineMarket = {};
		std::array<double, WMPG_POSITION_COUNT> lineExtra = {};
		for (const WMPGSquadPick& pick : target.picks)
			if (!pick.owned)
				{
				const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
				lineMarket[position] += pick.market;
				lineExtra[position] += m_parameters.Get("bids.lossShare") * pick.lossCredits * scale;
				}
		std::array<int, WMPG_POSITION_COUNT> lineCap = {};
		std::array<double, WMPG_POSITION_COUNT> lineScale = { 1.0, 1.0, 1.0, 1.0 };
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			lineCap[position] = base.GetInt(std::string("budget.maxCredits.") + "GDMA"[position]);
			if (lineCap[position] > 0 && lineMarket[position] + lineExtra[position] > lineCap[position])
				lineScale[position] = lineExtra[position] > 0.0 ? std::max(0.0, static_cast<double>(lineCap[position] - lineMarket[position])) / lineExtra[position] : 0.0;
			}

		target.totalCost = 0;
		target.spentByPosition = {};
		std::array<int, WMPG_POSITION_COUNT> lineBids = {};
		for (WMPGSquadPick& pick : target.picks)
			if (!pick.owned)
				{
				const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
				pick.price = pick.market + static_cast<int>(std::floor(m_parameters.Get("bids.lossShare") * pick.lossCredits * scale * lineScale[position]));
				lineBids[position] += pick.price;
				}
		// Eviter les multiples de 5 (mises rondes des adversaires) : +1 si la ligne reste sous son plafond.
		for (WMPGSquadPick& pick : target.picks)
			{
			const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
			if (!pick.owned)
				{
				if (pick.price > pick.market && pick.price % 5 == 0 && (lineCap[position] == 0 || lineBids[position] < lineCap[position]))
					{
					pick.price++;
					lineBids[position]++;
					}
				pick.maximum = std::max(pick.price, pick.market + static_cast<int>(std::lround(pick.lossCredits)));
				target.totalCost += pick.price;
				}
			target.spentByPosition[position] += pick.price;
			}

		// Mise maximale conseillee : ne pas depasser le plafond de la ligne en surencherissant sur un seul joueur.
		capNotes.clear();
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			if (lineCap[position] == 0) continue;
			for (WMPGSquadPick& pick : target.picks)
				if (!pick.owned && WMPGPositionIndex(dataSet.players[pick.playerIndex].position) == position)
					pick.maximum = std::max(pick.price, std::min(pick.maximum, lineCap[position] - (lineBids[position] - pick.price)));
			if (lineScale[position] < 1.0)
				capNotes.push_back(Format("Plafond %c : %d credits ; surencheres ramenees de %.0f a %d credits (mises %d).", "GDMA"[position], lineCap[position],
					lineExtra[position], lineBids[position] - lineMarket[position], lineBids[position]));
			}
		target.budget += reserve;
		return { perCredit, scale };
		};

	std::pair<double, double> winnerBids = { 0.0, 1.0 };
	if (useShortlist)
		for (std::size_t c = 0; c < candidates.size(); ++c)
			{
			const auto result = applyBids(candidates[c].plan, *candidates[c].variant);
			if (c == 0) { winnerBids = result; winnerCapNotes = capNotes; }
			}

	// --- Resultat : le meilleur candidat, et chaque candidat consultable ------------------
	WMPGSquadPlan plan = candidates.front().plan;
	plan.messages.push_back(Format("Effectif retenu : %s (%.3f pts de match par journee simulee).", candidates.front().label.c_str(), candidates.front().Average()));
	plan.messages.push_back(Format("Formations comparees sur %d journee(s) contre les effectifs %s, %d simulations par match.", gameweeks, referenceLabels.c_str(), simulations));
	{
	int known = 0;
	for (int g = 0; g < gameweeks; ++g)
		known += dataSet.league.homeByGameweek.contains(dataSet.league.firstGameweek + g) ? 1 : 0;
	const char* sideLabel = side == Side::Home ? "toujours a domicile" : side == Side::Away ? "toujours a l'exterieur"
		: known == gameweeks ? "calendrier MPG" : known > 0 ? "calendrier MPG partiel, sinon alterne" : "domicile et exterieur alternes";
	plan.messages.push_back(Format("Terrain : %s ; egalites de note : %s.", sideLabel,
		dataSet.tournament || dataSet.league.oneWay ? "l'attaquant passe (aller simple / tournoi)" : "l'equipe a domicile"));
	}

	for (const Candidate& candidate : candidates)
		{
		WMPGSquadAlternative alternative;
		alternative.label = candidate.label;
		alternative.points = candidate.Average();
		alternative.tie = candidates.front().Average() - candidate.Average() < noise;
		alternative.picks = candidate.plan.picks;
		alternative.counts = candidate.plan.counts;
		alternative.spentByPosition = candidate.plan.spentByPosition;
		alternative.totalCost = candidate.plan.totalCost;
		alternative.budget = candidate.plan.budget;
		alternative.expectedStarterGoals = candidate.plan.expectedStarterGoals;
		plan.alternatives.push_back(std::move(alternative));
		}

	if (useShortlist)
		{
		// Shortlist par poste (independante de la formation).
		const char* positionNames[WMPG_POSITION_COUNT] = { "G", "D", "M", "A" };
		const Variant& variant = *candidates.front().variant;
		const std::array<int, WMPG_POSITION_COUNT> starters = { 1, variant.defenders, variant.midfielders, variant.attackers };

		plan.messages.push_back(Format("Shortlist (tolerance %.0f %%, prix de marche estime) :", m_parameters.Get("shortlist.tolerance") * 100.0));
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			std::string line = Format("  %s : %d titulaire(s) parmi %zu :", positionNames[position], std::min(starters[position], 5), shortlist[position].size());
			for (std::size_t i = 0; i < shortlist[position].size() && i < 25; ++i)
				line += Format(" %s (%d)%s", dataSet.players[shortlist[position][i]].GetDisplayName().c_str(), marketBids[shortlist[position][i]].target, i + 1 < shortlist[position].size() ? "," : "");
			plan.messages.push_back(line);
			}

		plan.messages.push_back(Format("Mises : prix de marche + %.0f %% de la perte si la cible nous echappe (1 credit = %.2f d'objectif%s).",
			m_parameters.Get("bids.lossShare") * 100.0, winnerBids.first, winnerBids.second < 1.0 ? Format(", surencheres reduites a %.0f %% faute de budget", winnerBids.second * 100.0).c_str() : ""));
		for (const std::string& note : winnerCapNotes)
			plan.messages.push_back("  " + note);
		}

	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	plan.messages.push_back(Format("= : a egalite avec le premier (ecart inferieur au bruit de simulation, %.3f pt).", noise));
	plan.messages.push_back(Format("%zu candidats evalues en %.1f s.", candidates.size(), seconds));
	return plan;
	}
