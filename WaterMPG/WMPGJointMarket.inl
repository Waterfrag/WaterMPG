// Offres simultanees. Un adversaire reserve toutes ses mises, puis recupere
// les encheres perdues avant le tour suivant. Les memes marches servent a tous.
using AuctionWorld = WMPGJointBids::World;

int RivalPrice(const WMPGAuctionMarket::Sample& sample, int floor, double q)
	{
	const auto& v=sample.quantiles;
	for (std::size_t i=1;i<v.size();++i)
		if (q<=v[i].first)
			{
			const auto [a,x]=v[i-1];
			const auto [b,y]=v[i];
			const double t=b>a ? std::clamp((q-a)/(b-a),0.0,1.0) : 1;
			return std::max(floor,static_cast<int>(std::lround(x+t*(y-x))));
			}
	return std::max(floor,static_cast<int>(std::lround(v.back().second)));
	}

std::vector<AuctionWorld> DrawMarkets(const WMPGOptimizerInput& input, double competition,
	int count, unsigned seed, bool winTies = false)
	{
	const auto& data=input.dataSet;
	const int n=std::max(1,data.league.coachCount);
	const int turn=data.mercato.turn;
	std::mt19937 rng(seed);
	std::uniform_real_distribution<double> uniform;
	std::vector<AuctionWorld> worlds(count);
	std::vector<std::vector<AuctionWorld::Offer>> first(count);
	const auto size=data.players.size();
	for (auto& w:worlds)
		{
		w.available=input.available;
		w.threshold.resize(size);
		w.owner.assign(size,-1);
		w.paid.resize(size);
		// Soldes adverses lus dans la ligue ; a defaut, le notre en cours de mercato.
		if (static_cast<int>(data.mercato.opponentBudgets.size())==n-1) w.residual=data.mercato.opponentBudgets;
		else w.residual.assign(n-1,turn==1 ? data.league.budget : data.mercato.remainingBudget);
		}
	// Les taux et prix observes integrent deja le budget des coachs : supprimer en plus les offres qui depassent le solde
	// cumule compterait le budget deux fois et surestimerait nos chances. Seuls des soldes reels, en cours de mercato,
	// apportent une information nouvelle.
	const bool reserve=turn>1 && static_cast<int>(data.mercato.opponentBudgets.size())==n-1;
	std::vector<int> strata(count);
	std::iota(strata.begin(),strata.end(),0);
	for (std::size_t p=0;p<size;++p)
		{
		const auto& player=data.players[p];
		if (!input.available[p] || n==1) continue;
		if (std::any_of(data.mercato.ownedPlayers.begin(),data.mercato.ownedPlayers.end(),
			[&](const auto& own){return own.playerId==player.id;})) continue;
		const int floor=std::max(1,player.quotation);
		const auto market=player.auctionMarket && player.auctionMarket->Select(n) ?
			*player.auctionMarket : SyntheticMarket(floor,MarketPrice(player,input.bids[p]));
		const auto& sample=*market.Select(n);
		for (int round=0;round<2;++round)
			{
			const double gone=market.OpponentPurchaseRate(turn+round,n);
			if (gone<=0 || competition<=0) continue;
			const double free=std::pow(1-gone,double(n)/(n-1));
			const double noBid=std::pow(std::max(0.0,1-competition*gone),1.0/(n-1));
			const double base=std::pow(free,1.0/n);
			for (int c=0;c<n-1;++c)
				{
				std::shuffle(strata.begin(),strata.end(),rng);
				for (int d=0;d<count;++d)
					{
					const double u=(strata[d]+uniform(rng))/count;
					if (u<noBid || noBid>=1) continue;
					const double rank=base+(1-base)*(u-noBid)/(1-noBid);
					const double q=(std::pow(rank,n)-free)/(1-free);
					const int price=RivalPrice(sample,floor,q);
					(round ? worlds[d].next : first[d]).push_back({p,c,price,false});
					}
				}
			}
		}
	for (int d=0;d<count;++d)
		{
		auto& w=worlds[d];
		auto reserved=w.residual;
		std::vector<int> priority(n);
		std::iota(priority.begin(),priority.end(),0);
		std::shuffle(priority.begin(),priority.end(),rng);
		// Le dernier rang est le notre. A egalite, MPG retient l'offre la plus ancienne.
		auto bidEarly=[&]() { if (winTies) std::iter_swap(std::prev(priority.end()),std::max_element(priority.begin(),priority.end())); };
		bidEarly();
		std::shuffle(first[d].begin(),first[d].end(),rng);
		for (const auto& offer:first[d])
			{
			const auto p=offer.player;
			const int c=offer.coach;
			if (reserved[c]<offer.price) continue;
			if (reserve) reserved[c]-=offer.price;
			if (offer.price<w.paid[p] || (offer.price==w.paid[p] && priority[c]<priority[w.owner[p]])) continue;
			w.owner[p]=c;
			w.paid[p]=offer.price;
			w.threshold[p]=offer.price+(priority[c]>priority.back());
			w.available[p]=false;
			}
		for (std::size_t p=0;p<size;++p)
			if (w.owner[p]>=0) w.residual[w.owner[p]]-=w.paid[p];
		std::shuffle(w.next.begin(),w.next.end(),rng);
		std::shuffle(priority.begin(),priority.end(),rng);
		bidEarly();
		for (auto& offer:w.next) offer.priority=priority[offer.coach]>priority.back();
		}
	return worlds;
	}

// Ne jamais consulter les offres suivantes avant d'avoir choisi les replis.
WMPGSquadPlan CompleteMarket(const WMPGOptimizerInput& input, WMPGKnapsackSquadOptimizer& generator,
	WMPGMercatoDataSet& drawn, const std::vector<WMPGBidRange>& fallback,
	const AuctionWorld& w, const std::vector<std::pair<std::size_t,int>>& acquisitions)
	{
	drawn.mercato=input.dataSet.mercato;
	auto free=w.available;
	auto residual=w.residual;
	auto buy=[&](std::size_t p,int b)
		{
		drawn.mercato.ownedPlayers.push_back({drawn.players[p].id,b});
		drawn.mercato.remainingBudget-=b;
		free[p]=false;
		};
	for (const auto& [p,b]:acquisitions)
		{
		buy(p,b);
		if (w.owner[p]>=0) residual[w.owner[p]]+=w.paid[p];
		}
	auto complete=[&]()
		{
		auto squad=generator.Optimize({drawn,input.evaluations,fallback,free,input.cancelRequested});
		if (static_cast<int>(squad.picks.size())>drawn.league.maximumSquadSize) squad.feasible=false;
		return squad;
		};
	auto second=complete();
	if (!second.feasible) return second;
	std::vector<int> threshold(free.size());
	for (const auto& offer:w.next)
		{
		if (!free[offer.player] || residual[offer.coach]<offer.price) continue;
		residual[offer.coach]-=offer.price;
		auto& t=threshold[offer.player];
		t=std::max(t,offer.price+offer.priority);
		}
	bool lost=false;
	for (const auto& pick:second.picks)
		if (!pick.owned)
			{
			if (pick.price>=threshold[pick.playerIndex]) buy(pick.playerIndex,pick.price);
			else lost=true;
			}
	if (!lost) return second;
	for (std::size_t p=0;p<free.size();++p) if (threshold[p]) free[p]=false;
	return complete();
	}

WMPGJointBids::Result ImproveBids(WMPGSquadPlan& plan, const WMPGOptimizerInput& input,
	WMPGKnapsackSquadOptimizer& generator,
	double competition, double maxShare, int draws, int validation, int passes,
	double aversion, const std::vector<std::size_t>& newcomers, const std::function<void()>& cancel, bool winTies)
	{
	using namespace WMPGJointBids;
	const auto& data=input.dataSet;
	auto& base=generator.GetParameters();
	Limits limits{}, counts{}, maximum{}, depth{}, ownedPlayable{};
	const Limits starters={1,base.GetInt("formation.D"),base.GetInt("formation.M"),base.GetInt("formation.A")};
	auto playable=[&](std::size_t p){return input.evaluations[p].startProbability>=base.Get("depth.minStartProbability");};
	for (std::size_t k=0;k<limits.size();++k)
		{
		depth[k]=base.GetInt(std::string("depth.")+"GDMA"[k]);
		limits[k]=base.GetInt(std::string("budget.maxCredits.")+"GDMA"[k]);
		maximum[k]=data.league.PositionMaximum(k,base.GetInt(std::string("squad.max.")+"GDMA"[k]));
		}
	const int cap=maxShare>0 ? static_cast<int>(std::floor(maxShare*data.mercato.remainingBudget)) : plan.budget;
	std::vector<Target> targets;
	Prices initial;
	std::vector<WMPGSquadPick> picks, owned;
	std::set<std::size_t> seen;
	auto add=[&](WMPGSquadPick pick)
		{
		const auto& p=data.players[pick.playerIndex];
		const int floor=std::max(1,p.quotation);
		Target t{pick.playerIndex,WMPGPositionIndex(p.position),floor,std::max(floor,std::min(plan.budget,cap)),{}};
		const int n=data.league.coachCount;
		const auto market=(p.auctionMarket && p.auctionMarket->Select(n)) ? *p.auctionMarket : SyntheticMarket(floor,pick.market);
		for (int b=floor;b<=t.cap;++b)
			t.probabilities.push_back(std::clamp(1.0-competition*(1.0-market.WinProbability(b,data.mercato.turn,n,floor,winTies)),0.0,1.0));
		t.entry=std::clamp(pick.market,floor,t.cap);
		picks.push_back(pick);
		targets.push_back(std::move(t));
		initial.push_back(pick.price);
		};
	for (const auto& pick:plan.picks)
		{
		const auto line=WMPGPositionIndex(data.players[pick.playerIndex].position);
		seen.insert(pick.playerIndex);
		if (pick.owned && playable(pick.playerIndex)) ++ownedPlayable[line];
		if (!pick.owned) add(pick);
		else { owned.push_back(pick); ++counts[line]; }
		}
	for (const auto& pick:plan.picks)
		{
		const auto p=pick.fallback;
		if (pick.owned || p>=data.players.size() || !input.available[p] || !input.bids[p].affordable || !seen.insert(p).second) continue;
		WMPGSquadPick other;
		other.playerIndex=p;
		other.market=MarketPrice(data.players[p],input.bids[p]);
		other.value=input.evaluations[p].score;
		add(other);
		}
	// Joueurs que le redeploiement peut faire entrer.
	for (const std::size_t p:newcomers)
		{
		if (!seen.insert(p).second) continue;
		WMPGSquadPick other;
		other.playerIndex=p;
		other.market=MarketPrice(data.players[p],input.bids[p]);
		other.value=input.evaluations[p].score;
		add(other);
		targets.back().redeploy=true;
		}
	auto legal=[&](const Prices& prices)
		{
		auto number=counts, ready=ownedPlayable;
		int total=static_cast<int>(owned.size());
		for (std::size_t i=0;i<prices.size();++i)
			if (prices[i])
				{
				const auto& t=targets[i];
				++number[t.line];
				if (playable(t.player)) ++ready[t.line];
				++total;
				}
		for (std::size_t k=0;k<number.size();++k)
			if (ready[k]<std::min(maximum[k],starters[k]+depth[k]) || number[k]<data.league.minimumPlayers[k] || number[k]>std::max(counts[k],maximum[k])) return false;
		return total<=data.league.maximumSquadSize;
		};
	auto fallback=input.bids;
	for (std::size_t i=0;i<fallback.size();++i)
		if (fallback[i].affordable)
			fallback[i].target=fallback[i].maximum=MarketPrice(data.players[i],fallback[i]);
	WMPGMercatoDataSet drawn=data;
	auto rebuild=[&](const World& w,const Prices& prices,const std::vector<bool>& won)
		{
		std::vector<std::pair<std::size_t,int>> acquisitions;
		for (std::size_t i=0;i<targets.size();++i)
			if (won[i]) acquisitions.emplace_back(targets[i].player,prices[i]);
		const auto rebuilt=CompleteMarket(input,generator,drawn,fallback,w,acquisitions);
		return std::make_pair(rebuilt.feasible,rebuilt.objective);
		};
	auto draw=[&](int count,unsigned seed){return DrawMarkets(input,competition,count,seed,winTies);};
	auto result=Optimize(targets,initial,plan.budget,limits,draw,legal,draws,validation,passes,aversion,rebuild,cancel);
	if (!result.accepted) return result;
	const auto original=plan;
	plan.totalCost=0;
	plan.spentByPosition={};
	plan.picks=owned;
	plan.counts=counts;
	for (std::size_t i=0;i<targets.size();++i)
		if (result.prices[i])
			{
			auto pick=picks[i];
			pick.price=result.prices[i];
			pick.winProbability=targets[i].Chance(pick.price);
			plan.totalCost+=pick.price;
			plan.spentByPosition[targets[i].line]+=pick.price;
			++plan.counts[targets[i].line];
			plan.picks.push_back(pick);
			}
	// Reevaluation des rangs et valeurs avec les joueurs choisis imposes.
	drawn.mercato=data.mercato;
	for (const auto& pick:plan.picks)
		if (!pick.owned) drawn.mercato.ownedPlayers.push_back({data.players[pick.playerIndex].id,pick.price});
	std::vector<bool> none(data.players.size(),false);
	const auto fixed=generator.Optimize({drawn,input.evaluations,fallback,none,input.cancelRequested});
	if (!fixed.feasible || fixed.picks.size()!=plan.picks.size())
		{
		plan=original;
		result.prices=initial;
		result.accepted=false;
		return result;
		}
	plan.expectedStarterGoals=fixed.expectedStarterGoals;
	plan.objective=fixed.objective;
	for (auto& p:plan.picks)
		{
		const auto line=WMPGPositionIndex(data.players[p.playerIndex].position);
		for (const auto& scored:fixed.picks)
			if (scored.playerIndex==p.playerIndex) { p.value=scored.value; p.starter=scored.starter; break; }
		if (p.owned) continue;
		int headroom=plan.budget-plan.totalCost;
		if (limits[line]>0) headroom=std::min(headroom,limits[line]-plan.spentByPosition[line]);
		p.maximum=std::max(p.price,std::min({std::max(cap,data.players[p.playerIndex].quotation),p.price+headroom,static_cast<int>(std::floor(p.market+p.lossCredits))}));
		if (std::any_of(plan.picks.begin(),plan.picks.end(),[&](const auto& other){return other.playerIndex==p.fallback;}))
			p.fallback=static_cast<std::size_t>(-1);
		}
	std::stable_sort(plan.picks.begin(),plan.picks.end(),[&](const auto& a,const auto& b)
		{
		const auto x=data.players[a.playerIndex].position,y=data.players[b.playerIndex].position;
		return x!=y ? x<y : (a.starter!=b.starter ? a.starter : a.value>b.value);
		});
	return result;
	}
