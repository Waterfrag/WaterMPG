// Adaptateur interne du simulateur de mercato, sans interface ni reseau.
#include "WMPGSimulatedSquadOptimizer.cpp"
#include <cassert>
#include <iostream>

int main()
	{
	WMPGMercatoDataSet data;
	data.league.coachCount=2;
	data.league.budget=10;
	data.players.resize(20);
	std::vector<WMPGPlayerEvaluation> eval(20);
	std::vector<WMPGBidRange> bids(20);
	std::vector<bool> available(20,true);
	for (int i=0;i<20;++i)
		{
		auto& p=data.players[i];
		p.id=p.clubId=std::to_string(i);
		p.position=WMPGPositionFromIndex(i<2 ? 0 : i<8 ? 1 : i<14 ? 2 : 3);
		p.quotation=10;
		auto& sample=p.auctionMarket.emplace().samples[0];
		sample.sales=40;
		sample.buyRate={1,0,0};
		sample.quantiles={{0,3},{1,6}};
		eval[i].startProbability=1;
		eval[i].score=40-i;
		bids[i].affordable=true;
		bids[i].target=bids[i].maximum=10;
		}
	WMPGOptimizerInput input{data,eval,bids,available};
	// Tour 1 : les offres suivent la formule (1 - r + r F(b))^((N-1)/N), sans seconde contrainte de budget.
	for (const auto& w:DrawMarkets(input,1,100,123))
		assert(std::count(w.available.begin(),w.available.end(),false)==20);
	for (auto& p:data.players) { p.auctionMarket->samples[0].buyRate={0.8,0,0}; p.auctionMarket->samples[0].quantiles={{0,10},{1,30}}; }
	data.league.budget=40;
	{
	const auto drawn=DrawMarkets(input,1,1000,123);
	for (int b:{10,15,20,25})
		{
		double wins=0;
		for (const auto& w:drawn) for (std::size_t p=0;p<20;++p) wins+=w.Wins(p,b);
		assert(std::abs(wins/20000-data.players[0].auctionMarket->WinProbability(b,1,2,10))<0.015);
		}
	// Offres deposees tot : egalites gagnees, au tour courant comme au suivant.
	const auto early=DrawMarkets(input,1,1000,123,true);
	for (int b:{10,15,20,25})
		{
		double wins=0;
		for (const auto& w:early)
			{
			for (std::size_t p=0;p<20;++p) wins+=w.Wins(p,b);
			for (const auto& offer:w.next) assert(!offer.priority);
			}
		assert(std::abs(wins/20000-data.players[0].auctionMarket->WinProbability(b,1,2,10,true))<0.015);
		}
	}
	// Tour 2 avec soldes adverses connus : les credits sont reserves offre apres offre.
	data.league.budget=10;
	data.mercato.turn=2;
	data.mercato.opponentBudgets={10};
	for (auto& p:data.players) { p.auctionMarket->samples[0].buyRate={0,1,0}; p.auctionMarket->samples[0].quantiles={{0,3},{1,6}}; }
	auto worlds=DrawMarkets(input,1,100,123);
	for (const auto& w:worlds)
		{
		assert(w.residual[0]==0);
		assert(std::count(w.paid.begin(),w.paid.end(),10)==1);
		assert(std::count(w.available.begin(),w.available.end(),false)==1);
		}
	// Un attaquant est dispute uniquement au tour de repli.
	data.mercato.turn=1;
	data.mercato.opponentBudgets.clear();
	data.league.budget=data.mercato.remainingBudget=180;
	for (auto& p:data.players) p.auctionMarket->samples[0].buyRate={0,1,0};
	auto w=DrawMarkets(input,1,1,1).front();
	assert(w.next.size()==20 && w.residual[0]==180);
	w.next={{14,0,10,true}};
	auto drawn=data;
	WMPGKnapsackSquadOptimizer generator;
	generator.GetParameters().Set("formation.D",4);
	generator.GetParameters().Set("formation.A",2);
	for (const auto& key:{"G","D","M","A"}) generator.GetParameters().Set(std::string("budget.maxShare.")+key,1);
	auto contains=[](const WMPGSquadPlan& plan,int id)
		{
		assert(plan.feasible && plan.picks.size()==18);
		return std::any_of(plan.picks.begin(),plan.picks.end(),[&](const auto& pick){return pick.playerIndex==static_cast<std::size_t>(id);});
		};
	assert(!contains(CompleteMarket(input,generator,drawn,bids,w,{}),14));
	assert(drawn.mercato.remainingBudget==10);
	w.residual[0]=0;
	assert(contains(CompleteMarket(input,generator,drawn,bids,w,{}),14));
	// Si nous remportons le joueur 0, l'adversaire recupere ses 10 pour le tour suivant.
	w.owner[0]=0;
	w.paid[0]=10;
	w.available[0]=false;
	assert(!contains(CompleteMarket(input,generator,drawn,bids,w,{{0,10}}),14));
	assert(data.mercato.remainingBudget==180 && data.mercato.ownedPlayers.empty());
	std::cout<<"Budget and second round OK\n";
	// Tournoi : 18 joueurs au plus, sans minimum par poste. Sans profondeur imposee, il reste les 11 titulaires et un second gardien.
	auto tournament=data;
	tournament.tournament.emplace();
	tournament.league.budget=tournament.mercato.remainingBudget=120;
	WMPGOptimizerInput open{tournament,eval,bids,available};
	auto& options=generator.GetParameters();
	options.Set("budget.maxCredits.G",0);
	for (const auto& key:{"G","D","M","A"}) options.Set(std::string("depth.")+key,0);
	const auto thin=generator.Optimize(open);
	assert(thin.feasible && thin.picks.size()==12 && thin.totalCost<=120);
	assert(thin.counts[0]==2 && thin.counts[1]==4 && thin.counts[2]==4 && thin.counts[3]==2);
	options.Set("tournament.freeSize",0);
	assert(!generator.Optimize(open).feasible);
	tournament.league.budget=tournament.mercato.remainingBudget=1000;
	const auto exact=generator.Optimize(open);
	assert(exact.feasible && exact.picks.size()==18 && exact.counts[0]==2 && exact.counts[3]==4);
	options.Set("tournament.freeSize",1);
	const auto rich=generator.Optimize(open);
	assert(rich.feasible && rich.picks.size()<=18 && rich.objective>=exact.objective-1e-6);
	std::cout<<"Tournament squad size OK\n";
	}
