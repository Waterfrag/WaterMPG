#include "WMPGMercatoData.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>

const char* WMPGPositionShortName(WMPGPlayerPosition position)
	{
	switch (position)
		{
		case WMPGPlayerPosition::Goalkeeper: return "G";
		case WMPGPlayerPosition::Defender: return "D";
		case WMPGPlayerPosition::Midfielder: return "M";
		case WMPGPlayerPosition::Forward: return "A";
		}

	return "?";
	}

const char* WMPGPositionName(WMPGPlayerPosition position)
	{
	switch (position)
		{
		case WMPGPlayerPosition::Goalkeeper: return "Gardiens";
		case WMPGPlayerPosition::Defender: return "Defenseurs";
		case WMPGPlayerPosition::Midfielder: return "Milieux";
		case WMPGPlayerPosition::Forward: return "Attaquants";
		}

	return "?";
	}

const char* WMPGUltraPositionShortName(WMPGUltraPosition position)
	{
	switch (position)
		{
		case WMPGUltraPosition::Goalkeeper: return "G";
		case WMPGUltraPosition::CentralDefender: return "DC";
		case WMPGUltraPosition::FullBack: return "DL";
		case WMPGUltraPosition::DefensiveMidfielder: return "MD";
		case WMPGUltraPosition::OffensiveMidfielder: return "MO";
		case WMPGUltraPosition::Forward: return "A";
		case WMPGUltraPosition::Unknown: break;
		}

	return "?";
	}

const char* WMPGAvailabilityName(WMPGPlayerAvailability availability)
	{
	switch (availability)
		{
		case WMPGPlayerAvailability::Uncertain: return "Incertain";
		case WMPGPlayerAvailability::Injured: return "Blesse";
		case WMPGPlayerAvailability::Suspended: return "Suspendu";
		case WMPGPlayerAvailability::Absent: return "Absent";
		case WMPGPlayerAvailability::Available:
		case WMPGPlayerAvailability::Unknown: break;
		}

	return "";
	}

std::string WMPGPlayerProfile::GetDisplayName() const
	{
	if (firstName.empty()) return lastName;
	if (lastName.empty()) return firstName;

	return firstName.substr(0, 1) + ". " + lastName;
	}

const WMPGClubProfile* WMPGMercatoDataSet::FindClub(const std::string& clubId) const
	{
	const auto iterator = clubs.find(clubId);
	return iterator != clubs.end() ? &iterator->second : nullptr;
	}

const WMPGPlayerProfile* WMPGMercatoDataSet::FindPlayer(const std::string& playerId) const
	{
	for (const WMPGPlayerProfile& player : players)
		if (player.id == playerId)
			return &player;

	return nullptr;
	}

std::string WMPGMercatoDataSet::GetClubName(const std::string& clubId) const
	{
	const WMPGClubProfile* club = FindClub(clubId);

	if (club == nullptr) return clubId;
	if (!club->shortName.empty()) return club->shortName;

	return club->name;
	}

// --- Encheres MPGStats ------------------------------------------------------------------

namespace
	{
	// Fonction de repartition lineaire par morceaux du prix paye (continue a droite sur les paliers).
	double PriceDistribution(const std::vector<std::pair<double, double>>& quantiles, double price)
		{
		if (quantiles.empty() || price < quantiles.front().second) return 0.0;
		for (std::size_t i = quantiles.size(); i-- > 0;)
			if (quantiles[i].second <= price)
				{
				if (i + 1 == quantiles.size()) return 1.0;
				const auto& [p0, v0] = quantiles[i];
				const auto& [p1, v1] = quantiles[i + 1];
				return v1 > v0 ? p0 + (p1 - p0) * (price - v0) / (v1 - v0) : p0;
				}
		return 0.0;
		}
	}

const WMPGAuctionMarket::Sample* WMPGAuctionMarket::Select(int coachCount, int minimumSales) const
	{
	// Taille la plus proche parmi 6, 8 et 10 coachs.
	const int sizes[] = { 6, 8, 10 };
	int best = 1;
	for (int i = 0; i < 3; ++i)
		if (std::abs(sizes[i] - coachCount) < std::abs(sizes[best - 1] - coachCount))
			best = i + 1;
	if (samples[best].Valid() && samples[best].sales >= minimumSales) return &samples[best];
	if (samples[0].Valid()) return &samples[0];
	return samples[best].Valid() ? &samples[best] : nullptr;
	}

double WMPGAuctionMarket::MedianPrice(int coachCount) const
	{
	const Sample* sample = Select(coachCount);
	if (sample == nullptr) return 0.0;
	// Inverse de la repartition en 0,5.
	const auto& q = sample->quantiles;
	for (std::size_t i = 0; i + 1 < q.size(); ++i)
		if (q[i].first <= 0.5 && q[i + 1].first >= 0.5)
			return q[i + 1].first > q[i].first ? q[i].second + (q[i + 1].second - q[i].second) * (0.5 - q[i].first) / (q[i + 1].first - q[i].first) : q[i].second;
	return q.back().second;
	}

namespace
	{
	double PurchaseRate(const WMPGAuctionMarket::Sample& sample, int turn)
		{
		const int t = std::clamp(turn, 1, 3) - 1;
		double free = 1.0;
		for (int i = 0; i < t; ++i) free -= sample.buyRate[i];
		return free > 0 ? std::clamp(sample.buyRate[t]/free,0.0,1.0) : 0.0;
		}
	}

double WMPGAuctionMarket::OpponentPurchaseRate(int turn, int coachCount) const
	{
	const Sample* sample = Select(coachCount);
	if (!sample || coachCount <= 1) return 0.0;
	const double free = 1.0 - PurchaseRate(*sample, turn);
	return 1.0 - std::pow(free, (coachCount-1.0)/coachCount);
	}

double WMPGAuctionMarket::WinProbability(double bid, int turn, int coachCount, int floor, bool winTies) const
	{
	const Sample* sample = Select(coachCount);
	if (!sample || bid<floor) return 0.0;
	if (coachCount <= 1) return 1.0;
	const double rate = PurchaseRate(*sample, turn);
	// CDF du maximum sur N coachs, masse sans acheteur comprise.
	// Hypothese i.i.d. : la racine N-ieme donne la CDF d'un coach.
	auto individual = [&](double cutoff)
		{
		const double all = 1.0-rate + rate*(cutoff<floor ? 0.0 : PriceDistribution(sample->quantiles,cutoff));
		return std::pow(std::clamp(all,0.0,1.0),1.0/coachCount);
		};
	const double lower = individual(bid-0.5), upper = individual(bid+0.5);
	if (winTies) return std::clamp(std::pow(upper,coachCount-1.0),0.0,1.0);
	// Priorite uniforme a egalite : k rivaux ex aequo donnent 1/(k+1).
	// Moyenne des N termes lower^j * upper^(N-1-j), stable meme si lower == upper.
	double sum = 1.0, power = 1.0;
	for (int j = 1; j < coachCount; ++j)
		{
		power *= lower;
		sum = sum*upper + power;
		}
	return std::clamp(sum/coachCount,0.0,1.0);
	}

WMPGAuctionMarket::Sample WMPGBlendRecentSample(const WMPGAuctionMarket::Sample& current, const WMPGAuctionMarket::Sample& recent,
	double recentLeagues, double smoothingLeagues)
	{
	if (recentLeagues <= 0.0) return current;
	const double smoothing = current.Valid() ? std::max(0.0, smoothingLeagues) : 0.0;
	const double leagues = recentLeagues + smoothing;

	WMPGAuctionMarket::Sample result;
	result.sales = recent.sales + static_cast<int>(std::min<double>(smoothing, current.sales));
	for (std::size_t t = 0; t < result.buyRate.size(); ++t)
		result.buyRate[t] = (recentLeagues * recent.buyRate[t] + smoothing * current.buyRate[t]) / leagues;

	// Prix du premier tour : chaque source pese ses ventes de ce tour.
	const double recentWeight = recent.Valid() ? recentLeagues * recent.buyRate[0] : 0.0;
	const double currentWeight = smoothing * current.buyRate[0];
	if (recentWeight + currentWeight <= 0.0)
		{
		result.quantiles = recent.Valid() ? recent.quantiles : current.quantiles;
		return result;
		}
	std::vector<double> prices;
	if (recentWeight > 0.0) for (const auto& [p, price] : recent.quantiles) prices.push_back(price);
	if (currentWeight > 0.0) for (const auto& [p, price] : current.quantiles) prices.push_back(price);
	std::sort(prices.begin(), prices.end());
	prices.erase(std::unique(prices.begin(), prices.end()), prices.end());
	auto mixture = [&](double price)
		{
		double sum = 0.0;
		if (recentWeight > 0.0) sum += recentWeight * PriceDistribution(recent.quantiles, price);
		if (currentWeight > 0.0) sum += currentWeight * PriceDistribution(current.quantiles, price);
		return sum / (recentWeight + currentWeight);
		};
	for (const double price : prices)
		{
		// Limite a gauche puis valeur : garde les paliers (plusieurs quantiles au meme prix).
		const double before = mixture(price - 1e-6), at = mixture(price);
		if (at - before > 1e-4 || result.quantiles.empty()) result.quantiles.push_back({ before, price });
		if (at > result.quantiles.back().first) result.quantiles.push_back({ at, price });
		}
	return result;
	}

std::string WMPGPlayerProfile::LastMatchEvent::Describe() const
	{
	const std::string when = "J" + std::to_string(gameweek > 0 ? gameweek : realGameweek) + (gameweek > 0 ? "" : " (reelle, hors competition)")
		+ " (" + minute + ", " + date + ")";
	switch (kind)
		{
		case Kind::InjuryExit: return "sorti sur blessure " + when;
		case Kind::StraightRed: return "carton rouge " + when;
		case Kind::SecondYellow: return "second jaune (expulse) " + when;
		case Kind::YellowAccumulation: return std::to_string(yellowCards) + "e jaune de la saison " + when;
		}
	return when;
	}
