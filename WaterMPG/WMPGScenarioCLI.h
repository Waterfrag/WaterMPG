#pragma once
#include "WMPGScenarioBank.h"
#include <vector>
#include <stdexcept>
#include <limits>

namespace WMPGBank
{
struct Command
	{
	Request request;
	int league=0;
	bool details=false, refresh=false;
	std::wstring output=L"WaterMPG_scenarios.txt",division;
	};

inline Command Parse(const std::vector<std::wstring>& args)
	{
	Command command;
	auto& r=command.request;
	r.first=r.last=0;
	if(args.at(1)==L"--validate-scenarios") r.action=Action::Validate;
	else if(args[1]==L"--benchmark") { r.action=Action::Benchmark; command.league=1; }
	else if(args[1]!=L"--generate-scenarios") throw std::invalid_argument("Commande inconnue");
	for(std::size_t i=2;i<args.size();++i)
		{
		const auto& key=args[i];
		if(key==L"--market-lots") { r.marketLots=true; continue; }
		if(key==L"--all-lots") { r.allLots=true; continue; }
		if(key==L"--details") { command.details=true; continue; }
		if(key==L"--refresh") { command.refresh=true; continue; }
		if(++i>=args.size()) throw std::invalid_argument("Valeur manquante");
		const auto& value=args[i];
		auto number=[&]()
			{
			if(value.empty() || value.find_first_not_of(L"0123456789")!=std::wstring::npos)
				throw std::invalid_argument("Entier positif attendu");
			const int n=std::stoi(value);
			if(n<1) throw std::invalid_argument("Entier positif attendu");
			return n;
			};
		if(key==L"--league")
			command.league=value==L"PL"?2:value==L"L1"?1:value==L"L2"?4:value==L"LDC"?6:number();
		else if(key==L"--division") command.division=value;
		else if(key==L"--simulations") r.count=number();
		else if(key==L"--from") r.first=number();
		else if(key==L"--to") r.last=number();
		else if(key==L"--threads") r.workers=number();
		else if(key==L"--output") command.output=value;
		else throw std::invalid_argument("Option inconnue");
		}
	if(!command.league || r.count>1000000 || r.workers>16 || (r.last && r.first>r.last))
		throw std::invalid_argument("Verifier --league, --from, --to, --threads et --simulations");
	return command;
	}
}
