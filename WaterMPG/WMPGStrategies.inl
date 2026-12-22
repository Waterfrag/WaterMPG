// Distribution de feuilles, construite avant les tirages de performances.
void AssignBonus(WMPGTeamSheet& sheet, WMPGBonus bonus, const WMPGTeamSheet& rival,
	const std::vector<WMPGLineupForecast>& forecasts, const LineupBuilder& builder, const Squad& squad)
	{
	if (bonus == WMPGBonus::FourStrikers)
		sheet = builder.BuildBest(squad, WMPG_FOUR_STRIKERS_COMPOSITION);
	sheet.bonus = bonus;
	sheet.bonusTarget = -1;
	if (bonus != WMPGBonus::BoostOnePlayer && bonus != WMPGBonus::RemoveGoal) return;
	const bool own = bonus == WMPGBonus::BoostOnePlayer;
	double best = -1;
	for (int i : (own ? sheet : rival).starters)
		{
		if (i < 0 || (own && i == sheet.captain)) continue;
		const auto& f = forecasts[i];
		if (f.position == WMPGPlayerPosition::Goalkeeper) continue;
		const double value = own ? f.Score() : f.goalRate * f.playProbability;
		if (value > best) { best = value; sheet.bonusTarget = i; }
		}
	if (sheet.bonusTarget < 0) sheet.bonus = WMPGBonus::None;
	}

std::vector<WMPGTeamSheet> OpponentDraws(const WMPGMatchDay& day, const Settings& settings,
	const LineupBuilder& builder, const Squad& squad, const WMPGTeamSheet& base,
	const WMPGTeamSheet& rival, const std::vector<WMPGLineupForecast>& forecasts, int count)
	{
	const auto* team = day.FindTeam(day.opponentTeamId);
	if (!settings.mixOpponent || day.opponentKnownLineup || !team || squad.players.empty()) return {};
	std::mt19937 rng((static_cast<unsigned>(settings.seed) ^ 0xbaf51423u) + 7907u*static_cast<unsigned>(settings.firstScenario));
	std::vector<WMPGTeamSheet> choices;
	std::vector<double> weights;
	const auto history = day.history.find(day.opponentTeamId);
	int observed = 0, used = 0;
	std::map<std::string,int> formationCount;
	std::map<WMPGBonus,int> bonusCount;
	if (history != day.history.end())
		for (const auto& past : history->second)
			{
			++observed;
			++formationCount[past.composition];
			if (past.bonus != WMPGBonus::None) { ++used; ++bonusCount[past.bonus]; }
			}
	for (const auto& name : WMPGStandardCompositions())
		{
		auto sheet = builder.BuildBest(squad, name);
		if (std::find(sheet.starters.begin(),sheet.starters.end(),-1) != sheet.starters.end()) continue;
		choices.push_back(sheet);
		weights.push_back(0.15 + formationCount[name] + (name == base.composition ? 2.0 : 0));
		}
	if (choices.empty()) return {};
	std::vector<WMPGBonus> bonuses;
	std::vector<double> bonusWeights;
	int stock = 0;
	for (auto [bonus, qty] : team->bonuses)
		if (qty > 0 && bonus != WMPGBonus::None && bonus != WMPGBonus::Count)
			{
			stock += qty;
			bonuses.push_back(bonus);
			bonusWeights.push_back(qty * (1.0 + bonusCount[bonus]));
			}
	const double prior = std::min(1.0, static_cast<double>(stock)/(day.bonusHorizon > 0 ? day.bonusHorizon : day.RemainingGameweeks()));
	std::bernoulli_distribution use((used + 3*prior)/(observed+3));
	std::discrete_distribution<int> pick(weights.begin(),weights.end());
	std::discrete_distribution<int> select(bonusWeights.begin(),bonusWeights.end());
	std::vector<WMPGTeamSheet> draws;
	draws.reserve(count);
	for (int i = 0; i < count; ++i)
		{
		auto sheet = choices[pick(rng)];
		if (!bonuses.empty() && use(rng))
			AssignBonus(sheet, bonuses[select(rng)], rival, forecasts, builder, squad);
		draws.push_back(std::move(sheet));
		}
	return draws;
	}

struct Interval
	{
	double mean = 0, halfWidth = 0;
	};

Interval Paired(const std::vector<double>& a, const std::vector<double>& b)
	{
	const double n = static_cast<double>(a.size());
	if (n < 2 || a.size() != b.size()) return {};
	double sum = 0, squares = 0;
	for (std::size_t i = 0; i < a.size(); ++i)
		{
		const double diff = a[i] - b[i];
		sum += diff;
		squares += diff * diff;
		}
	return {sum/n, 1.96 * std::sqrt(std::max(0.0, squares - sum*sum/n)/(n*(n-1)))};
	}

std::string Decimal(double x)
	{
	char text[48];
	std::snprintf(text, sizeof(text), "%.4f", x);
	return text;
	}
