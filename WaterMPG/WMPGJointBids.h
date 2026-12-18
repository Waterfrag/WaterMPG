#pragma once

// Recherche locale sur les mises d'une liste de cibles avec retrait et substitution.
// Chaque issue conserve le meme marche adverse pour tous les vecteurs testes.
#include "WMPGSquadOptimizer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <random>
#include <utility>
#include <vector>

namespace WMPGJointBids
{
using Prices = std::vector<int>;
using Limits = std::array<int,WMPG_POSITION_COUNT>;
struct Target
	{
	std::size_t player, line;
	int floor, cap;
	std::vector<double> probabilities;
	int entry = 0;
	double Chance(int b) const { return b==0 ? 0.0 : probabilities.at(static_cast<std::size_t>(b-floor)); }
	};

struct Score
	{
	int failures = 0;
	double mean = 0, utility = 0;
	bool Better(const Score& other) const
		{
		return failures != other.failures ? failures < other.failures : utility > other.utility + 1e-8;
		}
	};

struct Result
	{
	Prices prices;
	Score before, proposed;
	bool accepted = false;
	int replans = 0;
	};

struct World
	{
	// Prix minimum gagnant (egalite deja tranchee). Zero si aucun rival.
	std::vector<int> threshold, owner, paid, residual;
	struct Offer { std::size_t player; int coach, price; bool priority; };
	std::vector<Offer> next;
	bool Wins(std::size_t p, int price) const { return price>0 && price>=threshold[p]; }
	std::vector<bool> available;
	// Le sac a dos compte le prix des joueurs acquis uniquement dans le budget restant.
	// Pour un meme ensemble de gagnants et une meme depense, le resultat est identique.
	std::map<std::pair<std::vector<bool>,int>,std::pair<bool,double>> cache;
	};

using Markets = std::function<std::vector<World>(int,unsigned)>;
using Rebuild = std::function<std::pair<bool,double>(const World&,const Prices&,const std::vector<bool>&)>;
using Legal = std::function<bool(const Prices&)>;

inline Result Optimize(const std::vector<Target>& targets, const Prices& initial, int budget, const Limits& limits,
	const Markets& draw, const Legal& legal, int draws, int validation,
	int passes, double aversion, const Rebuild& rebuild, const std::function<void()>& cancel)
	{
	Result result;
	result.prices=initial;
	if (targets.empty() || draws<1 || validation<1 || passes<1) return result;
	auto feasible = [&](const Prices& prices)
		{
		Limits line{};
		int cost=0;
		for (std::size_t i=0; i<targets.size(); ++i)
			{
			const auto& t=targets[i];
			if (!prices[i] && legal) continue;
			if (prices[i]<t.floor || prices[i]>t.cap) return false;
			cost+=prices[i];
			line[t.line]+=prices[i];
			if (limits[t.line]>0 && line[t.line]>limits[t.line]) return false;
			}
		return cost<=budget && (!legal || legal(prices));
		};
	if (!feasible(initial)) return result;
	auto evaluate = [&](const Prices& prices, std::vector<World>& worlds)
		{
		cancel();
		Score score;
		std::vector<double> values;
		values.reserve(worlds.size());
		std::vector<bool> won(targets.size());
		for (auto& w : worlds)
			{
			int cost=0;
			for (std::size_t i=0; i<targets.size(); ++i)
				{
				won[i]=w.Wins(targets[i].player,prices[i]);
				if (won[i]) cost+=prices[i];
				}
			auto [it,inserted]=w.cache.try_emplace(std::make_pair(won,cost));
			if (inserted)
				{
				cancel();
				it->second=rebuild(w,prices,won);
				++result.replans;
				}
			if (it->second.first) values.push_back(it->second.second);
			else ++score.failures;
			}
		if (values.empty()) return score;
		std::sort(values.begin(),values.end());
		score.mean=std::accumulate(values.begin(),values.end(),0.0)/values.size();
		const auto tail=std::max<std::size_t>(1,values.size()/10);
		const double worst=std::accumulate(values.begin(),values.begin()+tail,0.0)/tail;
		score.utility=score.mean-aversion*(score.mean-worst);
		return score;
		};

	auto training=draw(draws,731391u);
	auto current=initial;
	auto incumbent=evaluate(current,training);
	for (int pass=0; pass<passes; ++pass)
		{
		const auto previous=current;
		// Examiner les suppressions meme quand le budget est sature.
		for (int step : {0,6,3,1})
			{
			auto next=current;
			auto best=incumbent;
			// Indice fictif = budget libre. Tester aussi les transferts a budget constant.
			for (std::size_t from=0; from<=targets.size(); ++from)
				{
				if (from<targets.size() && (!current[from] || (step && current[from]-step<targets[from].floor))) continue;
				for (std::size_t to=0; to<=targets.size(); ++to)
					{
					if (from==to) continue;
					auto proposal=current;
					if (!step)
						{
						if (from<targets.size()) proposal[from]=0;
						if (to<targets.size())
							{
							if (current[to] || (from<targets.size() && targets[to].line!=targets[from].line)) continue;
							proposal[to]=targets[to].entry;
							}
						}
					else
						{
						if (from<targets.size()) proposal[from]-=step;
						if (to<targets.size())
							{
							if (!current[to]) continue;
							proposal[to]+=step;
							}
						}
					if (!feasible(proposal)) continue;
					const Score score=evaluate(proposal,training);
					if (score.Better(best)) { best=score; next=std::move(proposal); }
					}
				}
			current=std::move(next);
			incumbent=best;
			}
		if (current==previous) break;
		}
	if (current==initial) return result;
	// Le lot de validation sert une seule fois. L'audit du risque a sa propre graine.
	auto check=draw(validation,197353u);
	result.before=evaluate(initial,check);
	result.proposed=evaluate(current,check);
	result.accepted=result.proposed.Better(result.before) && result.proposed.failures<validation;
	if (result.accepted) result.prices=std::move(current);
	return result;
	}
}
