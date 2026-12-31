// Un seul TU pour acceder aux fonctions internes. Ne pas ajouter au projet de production.
#include "../WaterMPG/WMPGMonteCarloLineupOptimizer.cpp"
#include <cassert>
#include "WMPGScenarioCLI.h"
#include <iostream>
// Doublure : WMPGLineupOptimizer.cpp (dates Windows) n'est pas lie ici, et le mode live n'est pas teste.
std::optional<long long> WMPGKickoffMinutes(const std::string&) { return std::nullopt; }

int main()
	{
	const auto interval = Paired({3,1,0},{1,1,0});
	assert(std::abs(interval.mean-2.0/3)<1e-8 && std::abs(interval.halfWidth-1.96*2/3)<1e-8);
	assert(TitleShare({Standing{}, Standing{}},0)==0.5);
	assert(TitleShare({Standing{3,1,1},Standing{3,1,2}},0)==0);
	std::mt19937 rng(37);
	Scenario trial;
	trial.goals.resize(3);
	AllocateGoals({0,1,2},100000,1,{0.25,0.5,0},trial,rng);
	assert(std::abs(trial.goals[0]-25000)<1000 && std::abs(trial.goals[1]-50000)<1000 && !trial.goals[2]);
	std::vector<WMPGLineupForecast> f(5);
	for (int i=0;i<5;++i)
		{
		auto& p=f[i];
		p.fixture=0; p.home=true; p.baseRating=5; p.id=std::to_string(i);
		p.position=i==0 ? WMPGPlayerPosition::Goalkeeper : WMPGPlayerPosition::Forward;
		p.playProbability=i==1 ? 0 : 1; p.goalRate=3;
		}
	Settings settings;
	settings.uncertainty=true;
	auto draws=GenerateScenarios(2000,f,{{"H","A",1,0}},settings,nullptr);
	std::mt19937 scores(1);
	for (const auto& draw : draws)
		{
		const int goals=std::poisson_distribution<int>(1)(scores);
		assert(!draw.goals[0] && !draw.goals[1] && draw.ratings[1]<0);
		assert(draw.goals[2]+draw.goals[3]+draw.goals[4]<=goals);
		}
	// Deux buteurs, chacun a 1.5 pour un club a 1.0. Meme a 0-0
	// l'esperance conditionnelle avant le score vaut 0.5 par joueur.
	assert(std::abs(AllocateGoals({0,1},0,1,{1.5,1.5},trial,rng)-1.0/3)<1e-10);
	Settings center;
	center.ratingPerGoal=1;
	std::vector<WMPGLineupForecast> attack(2);
	for(auto& player : attack)
		{
		player.fixture=0; player.home=true; player.position=WMPGPlayerPosition::Forward;
		player.playProbability=1; player.goalRate=1.5; player.baseRating=5;
		player.residualDeviation=0;
		}
	double total=0;
	for(const auto& draw : GenerateScenarios(20000,attack,{{"H","A",1,0}},center,nullptr))
		{
		assert(draw.ratings[0]==std::min(10.0,4.5+draw.goals[0]));
		total+=draw.ratings[0];
		}
	assert(std::abs(total/20000-5)<0.025);
	WMPGMercatoDataSet data;
	WMPGMatchDay day;
	day.realGameweek=day.divisionGameweek=2; day.totalGameweeks=3;
	day.myTeamId="0"; day.opponentTeamId="1";
	for (int w=1;w<=3;++w)
		{
		day.schedule[w]={{"0","1",w,1,0},{"2","3",w,1,1}};
		for (int i=0;i<4;i+=2)
			{
			WMPGFixture g; g.gameweek=w; g.homeClubId=std::to_string(i); g.awayClubId=std::to_string(i+1);
			data.fixtures.push_back(g);
			}
		}
	for (int t=0;t<4;++t)
		{
		auto id=std::to_string(t);
		auto& team=day.teams[id]; team.id=id;
		team.bonuses[WMPGBonus::BoostAllPlayers]=1;
		for (int j=0;j<18;++j)
			{
			auto& p=data.players.emplace_back(); p.id=id+"_"+std::to_string(j);
			p.clubId=std::to_string((j+t)%4);
			p.position=static_cast<WMPGPlayerPosition>(j<2?0:j<8?1:j<14?2:3);
			auto& stats=p.currentSeason; stats.clubMatches=12; stats.matchesPlayed=stats.matchesStarted=11;
			stats.averageRating=5+j*.05; stats.goals=j/4; stats.minutes=950;
			team.squad.push_back(p.id);
			}
		}
	WMPGMonteCarloLineupOptimizer engine;
	auto& params=engine.GetParameters();
	params.Set("searchPasses",0); params.Set("seasonDraws",100);
	params.Set("uncertainty",1);
#include "bank.inl"
	WMPGLineupInput input{data,day}; input.simulations=200;
	for (int mode : {0,1,2})
		{
		params.Set("decision",mode);
		const auto plan=engine.Optimize(input);
		assert(plan.valid && plan.lineup.IsComplete());
		assert(plan.compositions.size()==WMPGStandardCompositions().size());
		for (const auto& c:plan.compositions) assert(c.lineup && c.lineup->IsComplete());
		assert(!plan.diagnostics.empty());
		if (mode==2) assert(plan.diagnostics.back().find("titre ")!=std::string::npos);
		std::cout<<mode<<" "<<plan.lineup.composition<<" "<<plan.diagnostics.back()<<std::endl;
		}
	const auto replay=engine.Optimize(input);
	assert(replay.diagnostics==engine.Optimize(input).diagnostics);
	for (const auto& id : {day.myTeamId,day.opponentTeamId})
		{
		auto copy=day;
		copy.teams.erase(id);
		assert(TitleProbabilities({data,copy},settings,{replay.lineup}).empty());
		}
	// Audit d'une feuille imposee : comparer chaque formation au meme moteur
	// independamment de l'ordre final et d'une reference de recherche invalide.
	for(auto b : {WMPGBonus::BoostAllPlayers,WMPGBonus::FourStrikers})
		{
		auto plan=replay;
		Settings model;
		model.mixOpponent=false;
		model.simulations=200;
		model.stress=0;
		WMPGMatch match;
		Squad us,them;
		for (const auto& forecast : plan.forecasts)
			{
			WMPGMatchPlayer player;
			player.id=forecast.id; player.position=forecast.position;
			const int i=match.AddPlayer(player);
			(i<plan.myForecastCount?us:them).players.push_back(i);
			}
		LineupBuilder builder(plan.forecasts,model,true);
		const auto rival=builder.BuildBest(them,"442");
		const auto standard=builder.BuildBest(us,"343");
		auto choice=builder.BuildBest(us,"532");
		AssignBonus(choice,b,rival,plan.forecasts,builder,us);
		std::vector<WMPGTeamSheet> sheets;
		for(auto& row:plan.compositions)
			{
			sheets.push_back(builder.BuildBest(us,row.composition));
			row.lineup=WMPGToLineupIds(match,sheets.back());
			row.evaluation.expectedPoints=-77;
			}
		plan.bonuses.clear();
		auto& option=plan.bonuses.emplace_back();
		option.bonus=b; option.recommended=true;
		plan.evaluationWithoutBonus.expectedPoints=-88;
		Forecaster forecaster(data,day,model);
		WMPGLineupEvaluation result;
		Decide(input,model,match,forecaster.GetFixtures(),builder,us,them,rival,sheets,
			standard,{},plan,choice,result);
		model.seed+=3000006;
		Simulator audit(match,day.home,model.simulations,plan.forecasts,forecaster.GetFixtures(),model,nullptr);
		auto reference=b==WMPGBonus::FourStrikers?standard:choice;
		reference.bonus=WMPGBonus::None;
		reference.bonusTarget=-1;
		const double expected=audit.Evaluate(reference,rival).expectedPoints;
		assert(plan.evaluationWithoutBonus.expectedPoints==expected);
		assert(plan.bonuses.front().gain==audit.Evaluate(choice,rival).expectedPoints-expected);
		for(const auto& row:plan.compositions)
			assert(row.evaluation.expectedPoints==audit.Evaluate(WMPGToTeamSheet(*row.lineup,match),rival).expectedPoints);
		}
	data.league.playoffGameweeks=1;
	day.schedule.erase(3);
	const auto playoff=engine.Optimize(input);
	assert(playoff.valid && playoff.diagnostics.back().find("titre ")!=std::string::npos);
	data.league.playoffGameweeks=0;
	day.schedule.erase(1);
	const auto missing=engine.Optimize(input);
	assert(missing.valid && missing.diagnostics.back().find("titre ")==std::string::npos);
	day.availableBonuses[WMPGBonus::Mirror]=1;
	const auto bonus=engine.Optimize(input);
	assert(bonus.valid && !bonus.bonuses.empty());
	// Reserve pour les playoffs : jamais recommandee en saison reguliere, ignoree une fois en playoffs.
	{
	params.Set("bonusMinGain",0);
	params.Set("decision",0);
	auto stock=day;
	stock.availableBonuses={{WMPGBonus::BoostAllPlayers,1}};
	const WMPGLineupInput free{data,stock,nullptr,false,200};
	auto played=engine.Optimize(free);
	assert(played.bonuses.size()==1 && !played.bonuses[0].reserved && played.bonuses[0].requiredGain>0);
	data.league.playoffGameweeks=1;
	stock.playoffReserve=std::map<WMPGBonus,int>{{WMPGBonus::BoostAllPlayers,1}};
	auto kept=engine.Optimize(free);
	assert(kept.bonuses.size()==1 && kept.bonuses[0].reserved==1 && !kept.bonuses[0].recommended && kept.lineup.bonus==WMPGBonus::None);
	stock.playoffReserve=std::map<WMPGBonus,int>{};      // Rien garde, derniere journee reguliere : a jouer maintenant.
	played=engine.Optimize(free);
	assert(played.bonuses[0].recommended && played.lineup.bonus==WMPGBonus::BoostAllPlayers);
	stock.playoffReserve=std::map<WMPGBonus,int>{{WMPGBonus::BoostAllPlayers,1}};
	stock.divisionGameweek=3;
	played=engine.Optimize(free);
	assert(played.bonuses[0].recommended && !played.bonuses[0].reserved);
	data.league.playoffGameweeks=0;
	params.Set("bonusMinGain",0.1);
	params.Set("decision",2);
	using Option=WMPGPlayoffBonusPlan::Option;
	const std::vector<Option> options{Option{{},0,17,.9,.26,.24},Option{{},1,17,.9,.31,.29},Option{{},2,17,.9,.32,.29},Option{{},3,17,.9,.36,.34}};
	assert(WMPGChoosePlayoffOption(options,0.01)==3);    // 2 ne vaut pas mieux que 1, mais 3 rapporte 5 points pour 2 bonus.
	assert(WMPGChoosePlayoffOption(options,0.03)==1);
	assert(WMPGChoosePlayoffOption(options,0.1)==0);
	// Choix manuel : McDo+ inutile en saison (toujours garde), Suarez et Zahia au choix.
	{
	const auto M=WMPGBonus::BoostOnePlayer, S=WMPGBonus::NerfGoalkeeper, Z=WMPGBonus::BoostAllPlayers;
	WMPGPlayoffBonusPlan p; p.valid=true;
	p.tried={Option{{{M,1}},0},Option{{{M,1},{S,1}},1},Option{{{M,1},{Z,1}},1},Option{{{M,1},{S,1},{Z,1}},2}};
	p.options={p.tried[0],p.tried[2],p.tried[3]}; p.chosen=1;
	assert(p.Chosen().keep==p.tried[2].keep);
	const std::map<WMPGBonus,int> suarez{{S,1}}, none, used{{S,1},{WMPGBonus::Mirror,1}}, twice{{S,2},{Z,1}};
	p.ApplyChoice(&suarez); assert(p.manual==1 && p.Chosen().keep==p.tried[1].keep && p.Recommended().keep==p.tried[2].keep);
	p.ApplyChoice(&none); assert(p.manual==0);
	p.ApplyChoice(&used); assert(p.manual==1);    // Miroir deja joue : le reste du choix tient.
	p.ApplyChoice(&twice); assert(p.manual==3);
	p.ApplyChoice(nullptr); assert(!p.manual && p.Chosen().keep==p.tried[2].keep);
	}
	}
	input.quick=true;
	assert(engine.Optimize(input).diagnostics.empty());
	std::atomic<bool> stop(true); input.cancelRequested=&stop;
	assert(!engine.Optimize(input).valid);
	std::cout<<"OK"<<std::endl;
	}
