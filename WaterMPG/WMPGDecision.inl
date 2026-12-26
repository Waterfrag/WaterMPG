// Finalistes fixes. Comparaisons appariees dans chaque environnement.
// La selection et l'audit final utilisent deux lots distincts.
void Decide(const WMPGLineupInput& input, const Settings& settings, const WMPGMatch& match,
	const std::vector<FixtureForecast>& fixtures, const LineupBuilder& builder, const Squad& mine,
	const Squad& opponent, const WMPGTeamSheet& predicted, const std::vector<WMPGTeamSheet>& refined,
	const WMPGTeamSheet& bestStandard, const std::map<WMPGBonus,WMPGTeamSheet>& bonusSheets,
	WMPGLineupPlan& plan, WMPGTeamSheet& recommended, WMPGLineupEvaluation& evaluation)
	{
	const auto& day = input.day;
	const auto& forecasts = plan.forecasts;
	std::vector<WMPGTeamSheet> sheets{recommended};
	std::set<std::string> seen{recommended.composition};
	if (recommended.bonus != WMPGBonus::FourStrikers)
		for (auto sheet : refined)
			{
			if (!seen.insert(sheet.composition).second) continue;
			AssignBonus(sheet,recommended.bonus,predicted,forecasts,builder,mine);
			if (sheet.bonus != recommended.bonus) continue;
			if (recommended.bonus == WMPGBonus::RemoveGoal) sheet.bonusTarget = recommended.bonusTarget;
			sheets.push_back(std::move(sheet));
			}
	const bool compare = sheets.size() > 1;

	const auto rival = builder.BuildBest(mine,"343");
	auto configure = [&](Simulator& sim, const Settings& model)
		{
		if (day.tournament) sim.SetDrawPoints(1.5);
		sim.Opponents(OpponentDraws(day,model,builder,opponent,predicted,rival,forecasts,model.simulations));
		};
	Settings validation = settings;
	validation.seed += 2000003;
	validation.latentSeed ^= 0x3111db5u;
	std::vector<std::vector<double>> pilot(sheets.size());
	std::vector<double> regret(sheets.size()), central(sheets.size());
	std::vector<int> wins(sheets.size());
	const int environments = !compare ? 0 : settings.Robustness() && (settings.decision == 1 || !input.lineupOnly) ? 9 : 1;
	for (int env = 0; env < environments; ++env)
		{
		auto players = forecasts;
		auto games = fixtures;
		const double delta = env%2 ? settings.stress : -settings.stress;
		for (std::size_t i = 0; i < players.size(); ++i)
			{
			auto& f = players[i];
			if ((env == 1 || env == 2) && static_cast<int>(i) >= plan.myForecastCount
				&& f.position == WMPGPlayerPosition::Goalkeeper) f.baseRating += delta;
			if ((env == 3 || env == 4) && f.playProbability > 0 && f.playProbability < 1)
				f.playProbability = std::clamp(f.playProbability + 0.2*delta,0.0,1.0);
			if (env == 5 || env == 6) f.residualDeviation *= 1 + 0.3*delta;
			if (env == 7 || env == 8) f.goalRate *= 1 + 0.3*delta;
			}
		if (env == 7 || env == 8)
			for (auto& game : games)
				{
				game.homeGoals *= 1 + 0.3*delta;
				game.awayGoals *= 1 + 0.3*delta;
				}
		Settings stressed=validation;
		stressed.environment=env;
		Simulator sim(match,day.home,validation.simulations,players,games,stressed,input.cancelRequested,input.threads);
		configure(sim,validation);
		std::vector<double> values;
		for (const auto& sheet : sheets)
			{
			if (sim.Cancelled()) return;
			values.push_back(sim.Evaluate(sheet,predicted,env ? nullptr : &pilot[values.size()]).expectedPoints);
			}
		if (!env) central = values;
		const double top = *std::max_element(values.begin(),values.end());
		for (std::size_t i = 0; i < sheets.size(); ++i)
			{
			regret[i] = std::max(regret[i],top-values[i]);
			if (top-values[i] < 1e-10) ++wins[i];
			}
		}
	std::vector<double> titles;
	if (compare && settings.decision == 2)
		{
		std::vector<WMPGLineupIds> ids;
		for (const auto& sheet : sheets) ids.push_back(WMPGToLineupIds(match,sheet));
		titles = TitleProbabilities(input,settings,ids);
		if (!titles.empty() && input.dataSet.league.playoffGameweeks)
			plan.messages.push_back("Playoffs simules : qualification au classement, premier contre dernier, nul departage au hasard.");
		if (titles.empty()) plan.messages.push_back("Titre indisponible (format, calendrier, scores ou effectifs incomplets). Objectif : points.");
		}
	// Second lot commun uniquement pour les finalistes proches du premier.
	if (compare && titles.empty() && settings.decision != 1)
		{
		const auto lead = static_cast<std::size_t>(std::max_element(central.begin(),central.end())-central.begin());
		std::vector<std::size_t> close;
		for (std::size_t i=0; i<sheets.size(); ++i)
			{
			const auto d = Paired(pilot[i],pilot[lead]);
			if (d.mean+d.halfWidth >= -1e-10) close.push_back(i);
			}
		if (close.size() > 1)
			{
			Settings extra = validation;
			extra.seed += 500003;
			extra.latentSeed ^= 0x84763au;
			Simulator more(match,day.home,extra.simulations,forecasts,fixtures,extra,input.cancelRequested,input.threads);
			configure(more,extra);
			for (auto i : close)
				central[i] = 0.5*(central[i]+more.Evaluate(sheets[i],predicted).expectedPoints);
			for (std::size_t i=0; i<sheets.size(); ++i)
				if (std::find(close.begin(),close.end(),i)==close.end()) central[i] = -1;
			plan.diagnostics.push_back("Lot supplementaire de " + std::to_string(extra.simulations) +
				" scenarios pour " + std::to_string(close.size()) + " finalistes proches.");
			}
		}
	auto utility = [&](std::size_t i) { return !titles.empty() ? titles[i] : settings.decision == 1 ? -regret[i] : central[i]; };
	std::size_t chosen = 0;
	for (std::size_t i = 1; i < sheets.size(); ++i)
		if (utility(i) > utility(chosen) + 1e-10 || (std::abs(utility(i)-utility(chosen)) < 1e-10 && central[i] > central[chosen])) chosen = i;
	recommended = sheets[chosen];
	if (input.lineupOnly) return;   // Compo choisie : l'audit ne sert qu'a l'affichage.
	// Audit hors selection : les intervalles sont ponctuels, pas simultanes.
	Settings audit = validation;
	audit.seed += 1000003;
	audit.latentSeed ^= 0x53014227u;
	Simulator check(match,day.home,audit.simulations,forecasts,fixtures,audit,input.cancelRequested,input.threads);
	configure(check,audit);
	std::vector<double> reference;
	evaluation = check.Evaluate(recommended,predicted,&reference);
	if (day.savedLineup && day.savedLineup->IsComplete())
		{
		auto saved = WMPGToTeamSheet(*day.savedLineup,match);
		plan.savedEvaluation = check.Evaluate(saved,predicted);
		if (saved.bonus != WMPGBonus::None && saved.bonus != WMPGBonus::FourStrikers)
			{
			saved.bonus = WMPGBonus::None;
			saved.bonusTarget = -1;
			plan.savedEvaluationWithoutBonus = check.Evaluate(saved,predicted);
			}
		}
	// Audit apparie. Le 424 exige son bonus : reference standard figee avant audit.
	WMPGTeamSheet baseline = recommended.bonus == WMPGBonus::FourStrikers ? bestStandard : recommended;
	baseline.bonus = WMPGBonus::None;
	baseline.bonusTarget = -1;
	plan.evaluationWithoutBonus = recommended.bonus == WMPGBonus::None ? evaluation : check.Evaluate(baseline,predicted);
	for (auto& formation : plan.compositions)
		{
		if (check.Cancelled()) return;
		if (formation.lineup)
			formation.evaluation = formation.composition == baseline.composition ? plan.evaluationWithoutBonus :
				check.Evaluate(WMPGToTeamSheet(*formation.lineup,match),predicted);
		}
	std::stable_sort(plan.compositions.begin(),plan.compositions.end(),[](const auto& a,const auto& b)
		{ return a.evaluation.expectedPoints > b.evaluation.expectedPoints; });
	for (auto& option : plan.bonuses)
		{
		if (check.Cancelled()) return;
		if (option.recommended)
			{
			option.target = recommended.bonusTarget < 0 ? "" : match.players[recommended.bonusTarget].id;
			option.evaluation = evaluation;
			}
		else
			{
			const auto sheet = bonusSheets.find(option.bonus);
			if (sheet == bonusSheets.end()) continue;
			option.evaluation = check.Evaluate(sheet->second,predicted);
			}
		option.gain = option.evaluation.expectedPoints - plan.evaluationWithoutBonus.expectedPoints;
		}
	std::stable_sort(plan.bonuses.begin(),plan.bonuses.end(),[](const auto& a,const auto& b) { return a.gain > b.gain; });
	if (!compare)
		{
		plan.diagnostics.push_back("4-2-4 impose. Gain audite face au " + baseline.composition + " sans bonus.");
		return;
		}
	plan.diagnostics.push_back("Audit independant, bonus fixe. Ecart en points vs " + recommended.composition +
		" (IC 95 % Monte Carlo)." + (environments > 1 ? " Regret en points, victoires par hypothese." : ""));
	for (std::size_t i = 0; i < sheets.size(); ++i)
		{
		if (check.Cancelled()) return;
		std::vector<double> sample;
		check.Evaluate(sheets[i],predicted,&sample);
		const auto ci = Paired(sample,reference);
		std::string row = sheets[i].composition + "   " + Decimal(ci.mean) + " [" + Decimal(ci.mean-ci.halfWidth)
			+ " ; " + Decimal(ci.mean+ci.halfWidth) + "]";
		if (environments > 1)
			row += "   regret " + Decimal(regret[i]) + "   " + std::to_string(wins[i]) + "/" + std::to_string(environments);
		if (!titles.empty()) row += "   titre " + Decimal(titles[i]*100) + " %";
		plan.diagnostics.push_back(row);
		}
	}
