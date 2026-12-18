// Inclus dans le namespace anonyme de l'optimiseur.
// Les tirages latents sont indexes par joueur, graine et trajectoire.
// Ils sont reutilises sur toute la saison. Les chocs de match changent de journee.
struct Latent
	{
	double participation, scoring, rating;
	};

unsigned PlayerSeed(unsigned seed, const std::string& id)
	{
	for (unsigned char ch : id) seed = (seed ^ ch) * 16777619u;
	return seed;
	}

Latent DrawLatent(const WMPGLineupForecast& f, const Settings& settings, std::mt19937& rng)
	{
	const auto& d = f.breakdown;
	double p = std::clamp(f.playProbability, 0.0, 1.0);
	const double n = std::max(2.0, d.seasonClubMatches + settings.previousSeasonMatches);
	// Approximation empirique centree sur les estimations regularisees.
	// Les probabilites forcees 0 et 1 restent exactes.
	if (p > 0 && p < 1)
		{
		const double a = std::gamma_distribution<double>(p*n, 1.0)(rng);
		const double b = std::gamma_distribution<double>((1-p)*n, 1.0)(rng);
		if (a+b > 0) p = a/(a+b);
		}
	const double shape = std::max(0.1, d.goalsObserved + settings.goalShrinkMatches * settings.goalPrior[Line(f.position)]);
	const double multiplier = std::gamma_distribution<double>(shape, 1.0/shape)(rng);
	const double se = f.residualDeviation / std::sqrt(std::max(1.0, d.ratingSample + settings.ratingShrinkMatches));
	return {p, multiplier, se * std::normal_distribution<double>()(rng)};
	}

struct Scenario
	{
	std::vector<float> ratings;
	std::vector<int> goals;
	};

// Une case par cote d'affiche. Le reliquat appartient aux joueurs hors simulation et aux CSC.
// Si la somme des intensites depasse celle du club, les parts sont renormalisees.
// Renvoie le facteur de reduction de l'esperance, y compris si le club
// n'a pas marque. Le centrage des notes ne doit pas dependre du score realise.
double AllocateGoals(const std::vector<int>& indices, int goals, double expected,
	const std::vector<double>& rates, Scenario& scenario, std::mt19937& rng)
	{
	if (indices.empty()) return 1.0;
	double sum = 0;
	for (int i : indices) sum += rates[i];
	if (sum <= 0) return 1.0;
	const double scale = expected / std::max(sum, expected);
	if (goals <= 0) return scale;
	std::uniform_real_distribution<double> lottery(0.0, std::max(sum, expected));
	for (int goal = 0; goal < goals; ++goal)
		{
		double ticket = lottery(rng);
		for (int i : indices)
			if ((ticket -= rates[i]) < 0)
				{
				++scenario.goals[i];
				break;
				}
		}
	return scale;
	}

std::vector<Scenario> GenerateScenarios(int count, const std::vector<WMPGLineupForecast>& forecasts,
	const std::vector<FixtureForecast>& fixtures, const Settings& settings, const std::atomic<bool>* cancel, WMPGBank::Page* page=nullptr)
	{
	const unsigned seed = static_cast<unsigned>(settings.seed);
	std::mt19937 scores(seed), events(seed ^ 0x7ef435adu), scoring(seed ^ 0x93311127u);
	std::uniform_real_distribution<double> uniform;
	std::normal_distribution<double> normal;
	std::vector<std::mt19937> latent;
	std::vector<std::vector<int>> groups(2 * fixtures.size());
	const auto size = forecasts.size();
	for (std::size_t i = 0; i < size; ++i)
		{
		const auto& f = forecasts[i];
		if (settings.uncertainty) latent.emplace_back(PlayerSeed(settings.latentSeed, f.id));
		if (f.fixture >= 0) groups[2*f.fixture + !f.home].push_back(static_cast<int>(i));
		}
	std::vector<int> clubGoals(groups.size());
	std::vector<double> rates(size), rawRatings(size);
	std::vector<Scenario> result;
	result.reserve(count);
	for (int s = 0; s < count; ++s)
		{
		if (cancel && cancel->load()) break;
		auto& scenario = result.emplace_back();
		scenario.ratings.resize(size);
		scenario.goals.resize(size);
		for (std::size_t j = 0; j < groups.size(); ++j)
			{
			const auto& fix = fixtures[j/2];
			const double mu = j%2 ? fix.awayGoals : fix.homeGoals;
			clubGoals[j] = mu > 0 ? std::poisson_distribution<int>(mu)(scores) : 0;
			}
		for (std::size_t i = 0; i < size; ++i)
			{
			const auto& f = forecasts[i];
			const auto draw = settings.uncertainty ? DrawLatent(f, settings, latent[i]) : Latent{f.playProbability,1,0};
			const bool plays = uniform(events) < draw.participation;
			const double z = normal(events);
			rates[i] = plays && f.position != WMPGPlayerPosition::Goalkeeper ? std::max(0.0, f.goalRate * draw.scoring) : 0;
			if (!plays) { scenario.ratings[i] = -1; continue; }
			double adjustment = 0;
			if (f.fixture >= 0)
				{
				const int j = 2*f.fixture + !f.home;
				adjustment = f.concededSensitivity * (f.clubGoalsAgainst - clubGoals[j^1])
					+ f.scoredSensitivity * (clubGoals[j] - f.clubGoalsFor);
				}
			else if (rates[i] > 0) // Affiche inconnue, aucun score de club disponible.
				scenario.goals[i] = std::poisson_distribution<int>(rates[i])(scoring);
			rawRatings[i] = f.baseRating + adjustment
				+ z*f.residualDeviation + draw.rating;

			}
		for (std::size_t j = 0; j < groups.size(); ++j)
			{
			const auto& fix = fixtures[j/2];
			const double scale = AllocateGoals(groups[j], clubGoals[j], j%2 ? fix.awayGoals : fix.homeGoals, rates, scenario, scoring);
			for (int i : groups[j]) rates[i] *= scale;
			}
		if(page)
			{
			// Deux cases de score puis les notes avant arrondi, pour les marges MPG.
			const auto offset=s*(size+2);
			for(std::size_t j=0;j<2;++j) (*page)[offset+j]={0,groups.empty()?0:clubGoals[j]};
			for(std::size_t i=0;i<size;++i)
				(*page)[offset+2+i]={scenario.ratings[i]<0 ? -1e20f : static_cast<float>(rawRatings[i]+
					(scenario.goals[i]-rates[i])*settings.ratingPerGoal),scenario.goals[i]};
			}
		for (std::size_t i = 0; i < size; ++i)
			if (scenario.ratings[i] >= 0)
				scenario.ratings[i] = static_cast<float>(std::clamp(RoundHalf(rawRatings[i]
					+ (scenario.goals[i]-rates[i])*settings.ratingPerGoal),1.0,10.0));
		}
	return result;
	}
