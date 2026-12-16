#include "WMPGValuePricingModel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
	{
	const char* PositionKey(std::size_t position)
		{
		return WMPGPositionShortName(WMPGPositionFromIndex(position));
		}
	}

WMPGValuePricingModel::WMPGValuePricingModel()
	{
	m_parameters.SetCurrentGroup("Marche");

	const std::array<int, WMPG_POSITION_COUNT> defaultDrafted = { 2, 7, 7, 5 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		m_parameters.AddFloat(std::string("market.draftedPerCoach.") + PositionKey(position),
			std::string("Joueurs achetes par coach (") + PositionKey(position) + ")",
			defaultDrafted[position], 1.0, 12.0,
			"Nombre moyen de joueurs de ce poste achetes par chaque coach : fixe le niveau 'remplacant'.");
		}

	m_parameters.AddFloat("market.budgetUsage", "Part du budget depensee", 0.92, 0.5, 1.0,
		"Part du budget total de la ligue effectivement depensee pendant le mercato.");
	m_parameters.AddFloat("market.premiumMin", "Prime de concurrence (2 coachs)", 0.15, 0.0, 2.0,
		"Surcout moyen au-dessus de la cote pour un joueur tres demande, dans une ligue a 2 coachs.");
	m_parameters.AddFloat("market.premiumMax", "Prime de concurrence (10 coachs)", 1.3, 0.0, 3.0,
		"Surcout moyen au-dessus de la cote pour un joueur tres demande, dans une ligue a 10 coachs.");
	m_parameters.AddFloat("market.popularityExponent", "Exposant de popularite", 2.0, 0.5, 5.0,
		"Plus il est eleve, plus la prime se concentre sur les joueurs les mieux cotes.");
	m_parameters.AddBool("market.mpgStats", "Prix observes (MPGStats)", true,
		"Quand MPGStats connait le joueur : prix de marche = prix median paye au premier tour dans les ligues de meme taille "
		"(plutot que la cote + prime estimee ci-dessus).");

	m_parameters.SetCurrentGroup("Valeur");

	m_parameters.AddFloat("value.exponent", "Convexite de la valeur", 1.4, 0.5, 3.0,
		"Exposant applique a l'ecart de note avec le remplacant : >1 valorise davantage les meilleurs joueurs.");
	const std::array<double, WMPG_POSITION_COUNT> defaultPositionWeight = { 0.8, 0.6, 1.0, 1.2 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_parameters.AddFloat(std::string("value.positionWeight.") + PositionKey(position), std::string("Valeur d'un point de note (") + PositionKey(position) + ")",
			defaultPositionWeight[position], 0.0, 3.0,
			"Part de l'argent de la ligue attribuee a un point de note au-dessus du remplacant, selon le poste. "
			"Un poids faible en defense conduit a payer les defenseurs pres de leur cote.");

	m_parameters.AddFloat("value.belowReplacementFloor", "Valeur plancher sous le remplacant", 0.5, 0.0, 1.0,
		"Pour un joueur sous le niveau remplacant : valeur = cote x max(plancher, note / note du remplacant).");

	m_parameters.SetCurrentGroup("Mise");

	m_parameters.AddFloat("bid.bargainShare", "Part de la bonne affaire misee", 0.3, 0.0, 1.0,
		"Si la valeur juste depasse le prix de marche : mise = marche + cette part de l'ecart.");
	m_parameters.AddFloat("bid.maxOverFair", "Depassement max de la valeur juste", 0.1, 0.0, 1.0,
		"Mise maximale = valeur juste x (1 + ce pourcentage x agressivite du tour).");
	m_parameters.AddFloat("turn.aggression1", "Agressivite tour 1", 1.0, 0.0, 2.0,
		"Multiplicateur de la prime de concurrence et du depassement au 1er tour.");
	m_parameters.AddFloat("turn.aggression2", "Agressivite tour 2", 0.8, 0.0, 2.0,
		"Idem au 2e tour (moins de concurrence, budgets entames).");
	m_parameters.AddFloat("turn.aggressionLater", "Agressivite tours suivants", 0.6, 0.0, 2.0,
		"Idem a partir du 3e tour.");
	m_parameters.AddBool("bid.avoidRoundNumbers", "Eviter les nombres ronds", true,
		"Ajoute 1 credit aux mises multiples de 5 pour gagner les egalites.");

	m_parameters.SetCurrentGroup("Budget du tour");

	m_parameters.AddFloat("budget.reservePerSlot", "Marge par place a combler", 0.0, 0.0, 20.0,
		"Credits gardes en plus de la cote minimale pour chaque place encore necessaire pour l'effectif minimal.");

	m_parameters.SetCurrentGroup({});
	}

std::string WMPGValuePricingModel::GetDescription() const
	{
	return "Valeur juste = cote + part de l'argent de la ligue au prorata de l'ecart de note avec le remplacant. "
		"Prix de marche = cote + prime de concurrence (nombre de coachs, popularite, tour). "
		"La fourchette est plafonnee par ce qu'on peut engager au tour courant.";
	}

std::vector<WMPGBidRange> WMPGValuePricingModel::Price(const WMPGPricingInput& input)
	{
	const WMPGMercatoDataSet& dataSet = input.dataSet;
	const WMPGLeagueContext& league = dataSet.league;
	const WMPGMercatoState& mercato = dataSet.mercato;

	const std::size_t playerCount = dataSet.players.size();
	std::vector<WMPGBidRange> ranges(playerCount);

	const int coachCount = std::max(2, league.coachCount);

	const double budgetUsage = m_parameters.Get("market.budgetUsage");
	const double premiumMin = m_parameters.Get("market.premiumMin");
	const double premiumMax = m_parameters.Get("market.premiumMax");
	const double popularityExponent = m_parameters.Get("market.popularityExponent");
	const double valueExponent = m_parameters.Get("value.exponent");
	const double belowReplacementFloor = m_parameters.Get("value.belowReplacementFloor");
	const double bargainShare = m_parameters.Get("bid.bargainShare");
	const double maxOverFair = m_parameters.Get("bid.maxOverFair");
	const bool avoidRoundNumbers = m_parameters.GetBool("bid.avoidRoundNumbers");
	const double reservePerSlot = m_parameters.Get("budget.reservePerSlot");

	const double turnAggression =
		mercato.turn <= 1 ? m_parameters.Get("turn.aggression1") :
		mercato.turn == 2 ? m_parameters.Get("turn.aggression2") :
		m_parameters.Get("turn.aggressionLater");

	// --- Joueurs par poste -------------------------------------------------
	std::array<std::vector<std::size_t>, WMPG_POSITION_COUNT> byPosition;

	for (std::size_t p = 0; p < playerCount; ++p)
		byPosition[WMPGPositionIndex(dataSet.players[p].position)].push_back(p);

	// --- Niveau remplacant et valeur au-dessus du remplacant ---------------
	std::array<double, WMPG_POSITION_COUNT> replacementScore = {};
	double totalExcessValue = 0.0;
	double totalDraftedQuotation = 0.0;

	std::vector<double> excessValue(playerCount, 0.0);

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		std::vector<std::size_t> sorted = byPosition[position];
		std::sort(sorted.begin(), sorted.end(), [&](std::size_t a, std::size_t b) { return input.evaluations[a].score > input.evaluations[b].score; });

		if (sorted.empty())
			continue;

		// Note deja exprimee dans une unite commune a tous les postes : pas de poids de poste.
		const bool neutral = input.evaluations[sorted.front()].positionNeutral;
		const double positionWeight = neutral ? 1.0 : m_parameters.Get(std::string("value.positionWeight.") + PositionKey(position));
		const double draftedPerCoach = m_parameters.Get(std::string("market.draftedPerCoach.") + PositionKey(position));
		const std::size_t drafted = std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(draftedPerCoach * coachCount)), 1, sorted.size());

		replacementScore[position] = input.evaluations[sorted[drafted - 1]].score;

		for (std::size_t rank = 0; rank < drafted; ++rank)
			{
			const std::size_t p = sorted[rank];
			const double excess = positionWeight * std::pow(std::max(0.0, input.evaluations[p].score - replacementScore[position]), valueExponent);

			excessValue[p] = excess;
			totalExcessValue += excess;
			totalDraftedQuotation += dataSet.players[p].quotation;
			}
		}

	// Argent "libre" de la ligue : budgets x part depensee - cotes des joueurs achetes. Reparti au prorata de
	// la valeur au-dessus du remplacant : moneyPerValue credits par unite de valeur.
	const double discretionaryMoney = std::max(0.0, coachCount * static_cast<double>(league.budget) * budgetUsage - totalDraftedQuotation);
	const double moneyPerValue = totalExcessValue > 0.0 ? discretionaryMoney / totalExcessValue : 0.0;

	// --- Popularite : rang de la cote au sein du poste ----------------------
	// popularite = (rang percentile de la cote dans le poste)^market.popularityExponent, dans [0, 1].
	std::vector<double> popularity(playerCount, 0.0);

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		std::vector<int> quotations;
		for (const std::size_t p : byPosition[position]) quotations.push_back(dataSet.players[p].quotation);
		std::sort(quotations.begin(), quotations.end());

		if (quotations.size() < 2) continue;

		for (const std::size_t p : byPosition[position])
			{
			const auto range = std::equal_range(quotations.begin(), quotations.end(), dataSet.players[p].quotation);
			const double rank = 0.5 * ((range.first - quotations.begin()) + (range.second - quotations.begin()) - 1);
			popularity[p] = std::pow(rank / (quotations.size() - 1), popularityExponent);
			}
		}

	// Prime de concurrence interpolee lineairement entre 2 coachs (premiumMin) et 10 coachs (premiumMax).
	const double coachRatio = std::clamp((coachCount - 2) / 8.0, 0.0, 1.0);
	const double basePremium = premiumMin + (premiumMax - premiumMin) * coachRatio;
	const bool useObservedPrices = m_parameters.GetBool("market.mpgStats");

	// --- Reserve pour completer l'effectif minimal --------------------------
	// Par poste : places manquantes pour l'effectif minimal MPG, chacune au prix des joueurs disponibles
	// les moins chers (cote) + budget.reservePerSlot.
	std::array<int, WMPG_POSITION_COUNT> owned = {};
	for (const WMPGOwnedPlayer& ownedPlayer : mercato.ownedPlayers)
		if (const WMPGPlayerProfile* player = dataSet.FindPlayer(ownedPlayer.playerId))
			owned[WMPGPositionIndex(player->position)]++;

	std::array<int, WMPG_POSITION_COUNT> needed = {};
	std::array<double, WMPG_POSITION_COUNT> reserve = {};
	std::array<double, WMPG_POSITION_COUNT> lastReservedSlot = {};
	double totalReserve = 0.0;

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		needed[position] = std::max(0, league.minimumPlayers[position] - owned[position]);

		std::vector<int> cheapest;
		for (const std::size_t p : byPosition[position])
			if (input.available[p])
				cheapest.push_back(dataSet.players[p].quotation);

		std::sort(cheapest.begin(), cheapest.end());

		for (int slot = 0; slot < needed[position]; ++slot)
			{
			const double cost = (slot < static_cast<int>(cheapest.size()) ? cheapest[slot] : 1) + reservePerSlot;
			reserve[position] += cost;
			lastReservedSlot[position] = cost;
			}

		totalReserve += reserve[position];
		}

	// --- Fourchettes ----------------------------------------------------------
	for (std::size_t p = 0; p < playerCount; ++p)
		{
		const WMPGPlayerProfile& player = dataSet.players[p];
		const WMPGPlayerEvaluation& evaluation = input.evaluations[p];
		const std::size_t position = WMPGPositionIndex(player.position);
		const double quotation = std::max(1, player.quotation);

		WMPGBidRange& range = ranges[p];

		// Valeur juste : cote + argent de la ligue par unite de valeur x poids x (note - remplacant)^exposant ;
		// sous le remplacant : cote x max(plancher, note / note du remplacant). Meme poids de poste que dans
		// le calcul de l'argent par unite de valeur (1 pour une note deja commune a tous les postes).
		const bool neutral = evaluation.positionNeutral;
		const double positionWeight = neutral ? 1.0 : m_parameters.Get(std::string("value.positionWeight.") + PositionKey(position));

		if (evaluation.score >= replacementScore[position])
			range.fairValue = quotation + moneyPerValue * positionWeight * std::pow(evaluation.score - replacementScore[position], valueExponent);
		else
			{
			const double ratio = replacementScore[position] > 0.0 ? evaluation.score / replacementScore[position] : 0.0;
			range.fairValue = quotation * std::max(belowReplacementFloor, ratio);
			}

		// Prix de marche : cote x (1 + prime x popularite x agressivite du tour), remplace par le prix median
		// observe sur MPGStats (ligues de meme taille) quand il est connu.
		range.marketEstimate = quotation * (1.0 + basePremium * popularity[p] * turnAggression);
		if (useObservedPrices && player.auctionMarket)
			if (const double median = player.auctionMarket->MedianPrice(dataSet.league.coachCount); median > 0.0)
				range.marketEstimate = std::max(quotation, median);

		// Fourchette brute : minimum = cote ; conseillee = marche + bid.bargainShare x (valeur - marche) si
		// bonne affaire, sinon la valeur juste ; maximum = valeur x (1 + bid.maxOverFair x agressivite).
		range.minimum = static_cast<int>(quotation);
		range.recommended = range.fairValue >= quotation;

		double target = range.fairValue > range.marketEstimate
			? range.marketEstimate + bargainShare * (range.fairValue - range.marketEstimate)
			: range.fairValue;

		double maximum = range.fairValue * (1.0 + maxOverFair * turnAggression);

		target = std::max(target, quotation);
		maximum = std::max(maximum, target);

		range.target = static_cast<int>(std::lround(target));
		range.maximum = static_cast<int>(std::floor(maximum));

		if (avoidRoundNumbers && range.target > range.minimum && range.target % 5 == 0)
			range.target++;

		range.maximum = std::max(range.maximum, range.target);

		// Plafond du tour : budget restant - reserve pour les autres places obligatoires (le joueur remplit
		// lui-meme une place de son poste : on retire la plus chere des places reservees de ce poste).
		const double reserveForOthers = totalReserve - (needed[position] > 0 ? lastReservedSlot[position] : 0.0);
		const int spendable = static_cast<int>(std::floor(mercato.remainingBudget - reserveForOthers));

		if (spendable < range.minimum)
			{
			range.affordable = false;
			range.comment = "Hors budget a ce tour";
			}

		if (range.maximum > spendable)
			{
			range.maximum = std::max(range.minimum, spendable);
			range.cappedByBudget = true;
			}

		range.target = std::clamp(range.target, range.minimum, range.maximum);

		if (range.comment.empty())
			{
			if (!range.recommended) range.comment = "Surcote";
			else if (range.fairValue > range.marketEstimate * 1.2) range.comment = "Bonne affaire probable";
			else if (range.cappedByBudget) range.comment = "Plafonne par le budget du tour";
			}
		}

	return ranges;
	}
