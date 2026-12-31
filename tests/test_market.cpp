#include "WMPGJointBids.h"
#include <cassert>
#include <iostream>
#include <stdexcept>

int main()
	{
	using namespace WMPGJointBids;
	WMPGAuctionMarket market;
	auto& sample=market.samples[2];
	sample.sales=100;
	sample.quantiles={{0,20},{1,20}};
	sample.buyRate={1,0,0};
	assert(market.WinProbability(20,1,8)==0.125);
	assert(market.WinProbability(19,1,8)==0);
	assert(market.WinProbability(21,1,8)==1);
	sample.buyRate={0.75,0.125,0};
	assert(std::abs(market.OpponentPurchaseRate(1,8)-(1-std::pow(0.25,7.0/8)))<1e-10);
	assert(std::abs(market.WinProbability(19,2,8)-std::pow(0.5,7.0/8))<1e-10);
	assert(market.WinProbability(1,3,8)==1);
	double last=0;
	sample.quantiles={{0,2},{.25,7},{.5,7},{.75,19},{1,30}};
	for (int b=1;b<40;++b)
		{
		double p=market.WinProbability(b,1,8);
		assert(p>=last && p<=1);
		last=p;
		}

	// Credits non mises : meilleur gain par credit, paliers franchis, plafonds respectes, rien sans gain.
		{
		const Target steep{0,1,10,20,{.2,.3,.4,.5,.5,.5,.5,.5,.5,.5,.5}};
		const Target plateau{1,2,10,20,{.5,.5,.5,.8,.8,.8,.8,.8,.8,.8,.8}};
		const Target sure{2,3,5,20,std::vector<double>(16,1.0)};
		const std::vector<Target> all={steep,plateau,sure};
		Prices prices={10,10,5};
		assert(SpreadRemainder(all,prices,10,{})==4 && prices==(Prices{13,13,5}));
		prices={10,10,5};
		assert(SpreadRemainder(all,prices,2,{})==0 && prices==(Prices{12,10,5}));
		prices={10,10,5};
		assert(SpreadRemainder(all,prices,10,{0,11,0,0})==6 && prices==(Prices{11,13,5}));
		prices={10,10,5};
		assert(SpreadRemainder(all,prices,0,{})==0 && prices==(Prices{10,10,5}));
		}

	// Prix recents : melange de ligues (30 recentes a 20 credits, 10 anciennes a 10 credits).
		{
		WMPGAuctionMarket::Sample old, recent;
		old.sales=100; old.buyRate={1,0,0}; old.quantiles={{0,10},{.5,10},{1,10}};
		recent.sales=30; recent.buyRate={1,0,0}; recent.quantiles={{0,20},{.5,20},{1,20}};
		const auto same=WMPGBlendRecentSample(old,recent,0);
		assert(same.sales==100 && same.quantiles==old.quantiles);
		WMPGAuctionMarket blended;
		blended.samples[2]=WMPGBlendRecentSample(old,recent,30);
		assert(blended.samples[2].sales==40);
		assert(blended.WinProbability(9,1,8)==0);
		assert(std::abs(blended.WinProbability(15,1,8)-std::pow(0.25,7.0/8))<1e-6);
		assert(blended.WinProbability(21,1,8)==1);
		for (std::size_t i=1;i<blended.samples[2].quantiles.size();++i)
			assert(blended.samples[2].quantiles[i]>=blended.samples[2].quantiles[i-1]);
		recent.buyRate={.5,.25,0};
		assert(std::abs(WMPGBlendRecentSample(old,recent,30).buyRate[0]-.625)<1e-12);
		recent.quantiles.clear(); recent.buyRate={};
		const auto unsold=WMPGBlendRecentSample(old,recent,30);
		assert(std::abs(unsold.buyRate[0]-.25)<1e-12 && unsold.quantiles.front().second==10);
		}

	// Loin des paliers : (1 - r + r F(b))^((N-1)/N).
	sample.quantiles={{0,20},{1,60}};
	sample.buyRate={0.6,0.2,0};
	market.samples[1]=market.samples[3]=sample;
	for (int b=25;b<60;b+=5)
		for (int n:{6,8,10})
			assert(std::abs(market.WinProbability(b,1,n)-std::pow(0.4+0.6*(b-20)/40.0,(n-1.0)/n))<1e-3);

	// Les prix historiques inferieurs au plancher deviennent des egalites.
	sample.quantiles={{0,5},{1,15}};
	sample.buyRate={1,0,0};
	assert(market.WinProbability(19,1,8,20)==0);
	assert(market.WinProbability(20,1,8,20)==0.125);
	assert(market.WinProbability(21,1,8,20)==1);
	// Offre la plus ancienne : egalites gagnees.
	assert(market.WinProbability(20,1,8,20,true)==1);
	assert(market.WinProbability(19,1,8,20,true)==0);
	auto markets=[](int n,unsigned)
		{
		World w;
		w.threshold={1,7};
		w.available={false,false};
		return std::vector<World>(n,w);
		};
	// Deux cibles. Le transfert doit debloquer la seconde sans perdre la premiere.
	std::vector<Target> targets={{0,0,1,7,{1,1,1,1,1,1,1}}, {1,1,1,7,{0,0,0,0,0,0,1}}};
	const Prices initial={7,1};
	auto rebuild=[](const World& w,const Prices& prices,const std::vector<bool>& won)
		{
		assert(won[0] && (won[1] || !w.available[1]));
		assert(prices[0]+prices[1]<=8);
		return std::make_pair(true,won[1]?20.0:10.0);
		};
	auto solve=[&](Limits limits, auto cancel)
		{
		return Optimize(targets,initial,8,limits,markets,{},8,16,2,0,rebuild,cancel);
		};
	auto result=solve({},[]{});
	assert(result.accepted && result.prices==Prices({1,7}));
	assert(result.before.mean==10 && result.proposed.mean==20);
	assert(solve({},[]{}).prices==result.prices);
	assert(!solve({0,6,0,0},[]{}).accepted);
	bool stopped=false;
	try { solve({},[]{throw std::runtime_error("stop");}); } catch (const std::runtime_error&) { stopped=true; }
	assert(stopped);

	// Debourser davantage ne sert a rien si le joueur est deja acquis.
	const auto save=Optimize({targets[0]},{7},8,{}, markets,{},8,16,1,0,
		[](const World&,const Prices& p,const auto&){ return std::make_pair(true,20.0-p.front()); },[]{});
	assert(save.accepted && save.prices.front()==1);
	const auto spend=Optimize({Target{1,0,1,7,{0,0,0,0,0,0,1}}},{1},8,{}, markets,{},8,16,1,0,
		[](const World&,const auto&,const auto& won){return std::make_pair(true,won[0]?20.0:5.0);},[]{});
	assert(spend.accepted && spend.prices.front()==7);
	const auto impossible=Optimize({targets[0]},{7},8,{}, markets,{},8,16,1,0,
		[](const World&,const Prices& p,const auto&){return std::make_pair(p.front()==7,20.0-p.front());},[]{});
	assert(!impossible.accepted && impossible.prices.front()==7);
	// Un retrait ne doit pas interdire au joueur de rester libre au tour suivant.
	auto open=[](int n,unsigned)
		{
		World w;
		w.threshold={0,0};
		w.available={true,true};
		return std::vector<World>(n,w);
		};
	auto payoff=[](const World& w,const Prices&,const auto& won)
		{
		assert(w.available[0]);
		return std::make_pair(true,10.0-2*won[0]+(won.size()>1 ? 5*won[1] : 0));
		};
	auto omit=Optimize({targets[0]},{1},8,{},open,[](const auto&){return true;},8,16,1,0,payoff,[]{});
	assert(omit.accepted && omit.prices[0]==0);
	targets[1].entry=7;
	targets[1].line=0;
	auto swap=Optimize(targets,{1,0},7,{},open,[](const Prices& p){return p[0] || p[1];},8,16,1,0,payoff,[]{});
	assert(swap.accepted && swap.prices==Prices({0,7}));
	std::cout<<"Joint bids OK\n";
	}
