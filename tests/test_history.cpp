// Fenetre glissante sur les matchs d'un joueur (WMPGMatchHistory), sans interface ni reseau.
#undef NDEBUG
#include "WMPGMatchHistory.h"
#include <cassert>
#include <cmath>
#include <iostream>

static bool Near(double a,double b) { return std::fabs(a-b)<1e-9; }

static WMPGPlayerMatchStats Match(int gameweek,double rating,int goals=0)
	{
	WMPGPlayerMatchStats match;
	match.gameweek=gameweek;
	match.played=match.started=rating>0;
	if (rating>0) match.rating=rating;
	match.goals=goals;
	return match;
	}

static WMPGPlayerSeasonStats Season(int length,double rating,int goals)
	{
	WMPGPlayerSeasonStats season;
	for (int gameweek=1;gameweek<=length;++gameweek) season.matches.push_back(Match(gameweek,rating,goals));
	season.clubMatches=season.matchesPlayed=season.matchesStarted=length;
	season.goals=length*goals;
	season.averageRating=rating;
	season.matchesComplete=true;
	return season;
	}

int main()
	{
	WMPGMatchHistorySettings settings;
	settings.window=10;
	settings.halfLife=2;

	// Demi-vie : poids 1, 2^-0.5, 1/2... ; la saison precedente suit la saison en cours, la fenetre coupe a 10 journees.
	WMPGPlayerProfile player;
	player.currentSeason=Season(4,6,0);
	player.previousSeason=Season(38,4,1);
	auto history=WMPGBuildMatchHistory(player,4,settings);
	assert(history.entries.size()==10);
	assert(Near(history.entries[0].weight,1) && Near(history.entries[2].weight,0.5));
	assert(!history.entries[3].previousSeason && history.entries[4].previousSeason);
	assert(history.entries[4].match->gameweek==38 && history.entries[4].age==4 && Near(history.entries[4].weight,0.25));
	assert(history.current.played==4 && history.previous.played==6);
	double recent=0,old=0;
	for (int age=0;age<10;++age) (age<4 ? recent : old)+=std::exp2(-age/2.0);
	assert(Near(history.played,recent+old) && Near(history.ratingSum,6*recent+4*old) && Near(history.goals,old));

	// Avant la premiere journee, seule la saison precedente compte ; plus tard elle sort de la fenetre.
	player.currentSeason={};
	history=WMPGBuildMatchHistory(player,0,settings);
	assert(history.entries.size()==10 && history.entries[0].age==0 && history.current.available==0);
	player.currentSeason=Season(12,6,0);
	history=WMPGBuildMatchHistory(player,12,settings);
	assert(history.previous.available==0 && Near(history.goals,0));

	// Sans demi-vie, tous les matchs de la fenetre comptent autant.
	settings.halfLife=0;
	assert(Near(WMPGBuildMatchHistory(player,12,settings).played,10));

	// Match non joue : compte dans la fenetre et le temps de jeu. Blessure : prend sa place dans la fenetre, sans compter.
	player.currentSeason.matches[11]=Match(12,0);
	player.currentSeason.matches[10]=Match(11,0);
	player.currentSeason.matches[10].absenceStatus=4;
	history=WMPGBuildMatchHistory(player,12,settings);
	assert(Near(history.available,9) && Near(history.played,8) && history.current.injured==1);
	// Statut publie avant la journee : meme effet, sauf si l'option est coupee.
	player.currentSeason.statusHistory[12]=3;
	assert(Near(WMPGBuildMatchHistory(player,12,settings).available,8));
	settings.statusHistory=false;
	assert(Near(WMPGBuildMatchHistory(player,12,settings).available,9));
	settings.statusHistory=true;
	// Journee en cours, pas encore jouee : ignoree.
	assert(Near(WMPGBuildMatchHistory(player,12,settings,[](int gameweek){return gameweek==12;}).available,8));

	// Detail partiel : le reste des totaux est reparti au poids moyen des journees inconnues.
	player.currentSeason=Season(12,6,1);
	player.previousSeason.reset();
	settings.halfLife=5;
	settings.window=30;
	const auto full=WMPGBuildMatchHistory(player,12,settings);
	player.currentSeason.matches.erase(player.currentSeason.matches.begin(),player.currentSeason.matches.begin()+9);
	player.currentSeason.matchesComplete=false;
	const auto partial=WMPGBuildMatchHistory(player,12,settings);
	assert(partial.entries.size()==3);
	assert(Near(partial.available,full.available) && Near(partial.played,full.played) && Near(partial.started,full.started));
	assert(Near(partial.ratingSum,full.ratingSum) && Near(partial.goals,full.goals));
	// Saison precedente sans detail (totaux seuls), hors de la fenetre pour l'essentiel.
	player.currentSeason={};
	player.previousSeason=Season(38,5,1);
	player.previousSeason->matches.clear();
	player.previousSeason->matchesComplete=false;
	settings.halfLife=0;
	settings.window=19;
	history=WMPGBuildMatchHistory(player,0,settings);
	assert(Near(history.played,19) && Near(history.goals,19) && Near(history.previous.played,19));

	// Aucune donnee.
	history=WMPGBuildMatchHistory(WMPGPlayerProfile{},5,settings);
	assert(history.available==0 && history.played==0 && history.entries.empty());
	std::cout<<"Match history OK\n";
	}
