#include "WMPGDistributionView.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
	{
	const ImU32 COLOR_CURVE = IM_COL32(110, 170, 255, 255);
	const ImU32 COLOR_FILL = IM_COL32(110, 170, 255, 70);
	const ImU32 COLOR_AXIS = IM_COL32(150, 150, 150, 255);
	const ImU32 COLOR_GRID = IM_COL32(150, 150, 150, 50);
	const ImU32 COLOR_LOSS = IM_COL32(255, 90, 90, 28);
	const ImU32 COLOR_WIN = IM_COL32(90, 230, 90, 28);
	const ImU32 COLOR_MEAN = IM_COL32(255, 255, 255, 255);
	const ImU32 COLOR_MEDIAN = IM_COL32(255, 210, 70, 255);
	const ImU32 COLOR_QUANTILE = IM_COL32(190, 190, 190, 255);
	const ImU32 COLOR_ACTUAL = IM_COL32(255, 80, 80, 255);

	// Pas "rond" (1, 2, 2.5, 5 x 10^n) proche de value.
	double NiceStep(double value)
		{
		if (value <= 0.0) return 1.0;
		const double magnitude = std::pow(10.0, std::floor(std::log10(value)));
		for (const double factor : { 1.0, 2.0, 2.5, 5.0, 10.0 })
			if (factor * magnitude >= value) return factor * magnitude;
		return 10.0 * magnitude;
		}

	std::string FormatValue(double value, int decimals)
		{
		char buffer[32];
		std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
		return buffer;
		}

	void DashedLine(ImDrawList* draw, float x, float top, float bottom, ImU32 color)
		{
		for (float y = top; y < bottom; y += 6.0f)
			draw->AddLine(ImVec2(x, y), ImVec2(x, (std::min)(y + 3.0f, bottom)), color, 1.0f);
		}
	}

void WMPGDrawDistribution(const WMPGDistribution& distribution, const WMPGDistributionStyle& style)
	{
	if (!style.title.empty()) ImGui::TextUnformatted(style.title.c_str());
	if (distribution.Empty())
		{
		ImGui::TextDisabled("Aucune simulation.");
		return;
		}

	const double mean = distribution.Mean();
	const double median = distribution.Quantile(0.5);
	const double low = distribution.Quantile(0.2);
	const double high = distribution.Quantile(0.8);

	// Classes centrees sur les multiples du pas ; queues extremes (0,5 % de chaque cote) hors cadre.
	double first = distribution.Quantile(0.005);
	double last = distribution.Quantile(0.995);
	if (style.range) { first = style.range->first; last = style.range->second; }
	if (style.actual) { first = (std::min)(first, *style.actual); last = (std::max)(last, *style.actual); }
	const double width = style.binWidth > 0.0 ? style.binWidth : NiceStep((last - first) / 30.0);
	const long long firstBin = std::llround(first / width);
	const long long lastBin = std::llround(last / width);
	const int binCount = static_cast<int>(lastBin - firstBin + 1);

	std::vector<int> counts(static_cast<std::size_t>(binCount), 0);
	for (const float value : distribution.samples)
		{
		const long long bin = std::llround(value / width) - firstBin;
		if (bin >= 0 && bin < binCount) counts[static_cast<std::size_t>(bin)]++;
		}
	const int maxCount = (std::max)(1, *std::max_element(counts.begin(), counts.end()));

	// Densite lissee : noyau gaussien, largeur de Silverman (depend de la dispersion et du nombre de tirages).
	double bandwidth = 0.0;
	if (style.smooth)
		{
		double variance = 0.0;
		for (const float value : distribution.samples) variance += (value - mean) * (value - mean);
		const double deviation = std::sqrt(variance / static_cast<double>(distribution.samples.size()));
		const double quartiles = (distribution.Quantile(0.75) - distribution.Quantile(0.25)) / 1.34;
		const double spread = quartiles > 0.0 ? (std::min)(deviation, quartiles) : deviation;
		bandwidth = (std::max)(0.01, 0.9 * spread * std::pow(static_cast<double>(distribution.samples.size()), -0.2));
		}

	// Cadre.
	const float fontHeight = ImGui::GetTextLineHeight();
	const ImVec2 size(380.0f, 150.0f);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float left = origin.x + 34.0f;
	const float right = origin.x + size.x - 8.0f;
	const float zoneTop = origin.y + 4.0f;
	const float top = zoneTop + (style.resultZones ? fontHeight + 4.0f : 0.0f);     // Bandeau des % victoire / nul / defaite.
	const float bottom = origin.y + size.y - fontHeight - 6.0f;
	ImDrawList* draw = ImGui::GetWindowDrawList();

	const double xMin = style.smooth ? (std::max)(0.0, first - 3.0 * bandwidth) : (static_cast<double>(firstBin) - 0.5) * width;
	const double xMax = style.smooth ? last + 3.0 * bandwidth : (static_cast<double>(lastBin) + 0.5) * width;
	auto toX = [&](double value)
		{
		const float share = static_cast<float>((value - xMin) / (std::max)(1e-9, xMax - xMin));
		return left + (style.reversed ? 1.0f - share : share) * (right - left);
		};
	auto toY = [&](double count) { return bottom - static_cast<float>(count / maxCount) * (bottom - top); };

	if (style.resultZones)
		{
		const float lossEdge = std::clamp(toX(-0.5), left, right);
		const float winEdge = std::clamp(toX(0.5), left, right);
		if (lossEdge > left) draw->AddRectFilled(ImVec2(left, zoneTop), ImVec2(lossEdge, bottom), COLOR_LOSS);
		if (winEdge < right) draw->AddRectFilled(ImVec2(winEdge, zoneTop), ImVec2(right, bottom), COLOR_WIN);

		// Part des simulations dans chaque zone (note < -0,5 : defaite, > 0,5 : victoire), au centre de sa zone.
		const auto lossEnd = std::lower_bound(distribution.samples.begin(), distribution.samples.end(), -0.5f);
		const auto winBegin = std::upper_bound(distribution.samples.begin(), distribution.samples.end(), 0.5f);
		const double total = static_cast<double>(distribution.samples.size());
		const double loss = static_cast<double>(lossEnd - distribution.samples.begin()) / total;
		const double win = static_cast<double>(distribution.samples.end() - winBegin) / total;
		const double drawShare = (std::max)(0.0, 1.0 - loss - win);

		struct Label { std::string text; float center; ImU32 color; };
		const Label labels[] = {
			{ "D " + FormatValue(100.0 * loss, 0) + " %", (left + lossEdge) * 0.5f, IM_COL32(255, 130, 130, 255) },
			{ "N " + FormatValue(100.0 * drawShare, 0) + " %", (lossEdge + winEdge) * 0.5f, IM_COL32(210, 210, 210, 255) },
			{ "V " + FormatValue(100.0 * win, 0) + " %", (winEdge + right) * 0.5f, IM_COL32(130, 235, 130, 255) } };

		// De gauche a droite sans chevauchement, dans le cadre.
		float previousRight = left - 6.0f;
		for (const Label& label : labels)
			{
			const float textWidth = ImGui::CalcTextSize(label.text.c_str()).x;
			float x = std::clamp(label.center - textWidth * 0.5f, left, right - textWidth);
			x = (std::max)(x, previousRight + 6.0f);
			draw->AddText(ImVec2(x, zoneTop + 1.0f), label.color, label.text.c_str());
			previousRight = x + textWidth;
			}
		}

	// Graduations en abscisse.
	double tick = NiceStep((xMax - xMin) / 8.0);
	if (style.range) tick = (std::max)(1.0, std::ceil(tick / width)) * width;     // Graduations sur des valeurs possibles seulement.
	const int tickDecimals = tick >= 1.0 ? 0 : tick >= 0.1 ? 1 : 2;
	for (double value = std::ceil(xMin / tick) * tick; value <= xMax + 1e-9; value += tick)
		{
		const float x = toX(value);
		draw->AddLine(ImVec2(x, top), ImVec2(x, bottom), COLOR_GRID);
		const std::string label = FormatValue(std::fabs(value) < 1e-9 ? 0.0 : value, tickDecimals);
		const float textWidth = ImGui::CalcTextSize(label.c_str()).x;
		draw->AddText(ImVec2(x - textWidth * 0.5f, bottom + 3.0f), COLOR_AXIS, label.c_str());
		}
	draw->AddLine(ImVec2(left, bottom), ImVec2(right, bottom), COLOR_AXIS);
	draw->AddLine(ImVec2(left, top), ImVec2(left, bottom), COLOR_AXIS);
	if (!style.smooth)
		{
		const std::string maxLabel = std::to_string(maxCount);
		draw->AddText(ImVec2(left - ImGui::CalcTextSize(maxLabel.c_str()).x - 4.0f, top - 2.0f), COLOR_AXIS, maxLabel.c_str());
		draw->AddText(ImVec2(left - ImGui::CalcTextSize("0").x - 4.0f, bottom - fontHeight + 2.0f), COLOR_AXIS, "0");
		}

	// Barres et courbe.
	std::vector<ImVec2> curve;
	if (style.smooth)
		{
		constexpr int POINTS = 160;
		std::vector<double> density(POINTS + 1, 0.0);
		for (int i = 0; i <= POINTS; ++i)
			for (const float value : distribution.samples)
				{
				const double z = (xMin + (xMax - xMin) * i / POINTS - value) / bandwidth;
				density[static_cast<std::size_t>(i)] += std::exp(-0.5 * z * z);
				}
		const double peak = (std::max)(1e-9, *std::max_element(density.begin(), density.end()));
		for (int i = 0; i <= POINTS; ++i)
			curve.push_back(ImVec2(toX(xMin + (xMax - xMin) * i / POINTS), bottom - static_cast<float>(density[static_cast<std::size_t>(i)] / peak) * (bottom - top)));
		for (std::size_t i = 0; i + 1 < curve.size(); ++i)
			draw->AddQuadFilled(curve[i], curve[i + 1], ImVec2(curve[i + 1].x, bottom), ImVec2(curve[i].x, bottom), COLOR_FILL);
		// Un trait par tirage : le lissage ne cache pas leur petit nombre.
		if (distribution.samples.size() <= 200)
			for (const float value : distribution.samples)
				if (value >= xMin && value <= xMax) draw->AddLine(ImVec2(toX(value), bottom - 6.0f), ImVec2(toX(value), bottom), COLOR_CURVE);
		}
	else for (int b = 0; b < binCount; ++b)
		{
		const double center = static_cast<double>(firstBin + b) * width;
		const float side = style.reversed ? -0.5f : 0.5f;     // x0 : bord gauche a l'ecran.
		const float x0 = toX(center - side * width);
		const float x1 = toX(center + side * width);
		const float y = toY(counts[static_cast<std::size_t>(b)]);
		if (counts[static_cast<std::size_t>(b)] > 0) draw->AddRectFilled(ImVec2(x0 + 0.5f, y), ImVec2(x1 - 0.5f, bottom), COLOR_FILL);
		curve.push_back(ImVec2(toX(center), y));
		}
	if (curve.size() >= 2) draw->AddPolyline(curve.data(), static_cast<int>(curve.size()), COLOR_CURVE, ImDrawFlags_None, 2.0f);

	// Reperes.
	DashedLine(draw, toX(low), top, bottom, COLOR_QUANTILE);
	DashedLine(draw, toX(high), top, bottom, COLOR_QUANTILE);
	draw->AddLine(ImVec2(toX(median), top), ImVec2(toX(median), bottom), COLOR_MEDIAN, 2.0f);
	draw->AddLine(ImVec2(toX(mean), top), ImVec2(toX(mean), bottom), COLOR_MEAN, 1.5f);
	if (style.actual) draw->AddLine(ImVec2(toX(*style.actual), top), ImVec2(toX(*style.actual), bottom), COLOR_ACTUAL, 2.5f);

	ImGui::Dummy(size);

	// Legende.
	const int decimals = style.decimals;
	ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR_MEAN), "moyenne %s", FormatValue(mean, decimals).c_str());
	ImGui::SameLine();
	ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR_MEDIAN), "  mediane %s", FormatValue(median, decimals).c_str());
	ImGui::SameLine();
	ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR_QUANTILE), "  20 %% : %s   80 %% : %s", FormatValue(low, decimals).c_str(), FormatValue(high, decimals).c_str());
	if (style.actual)
		{
		const double below = static_cast<double>(std::lower_bound(distribution.samples.begin(), distribution.samples.end(), static_cast<float>(*style.actual)) - distribution.samples.begin());
		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR_ACTUAL), "reel %s (%.0f %% des simulations en dessous)", FormatValue(*style.actual, decimals).c_str(),
			100.0 * below / static_cast<double>(distribution.samples.size()));
		}

	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
	std::string footer = (style.valueLabel.empty() ? std::string("Valeur") : style.valueLabel) + (style.smooth ? " en abscisse, frequence lissee en ordonnee, un trait par tirage (" : " en abscisse, nombre de simulations en ordonnee (")
		+ std::to_string(distribution.Total()) + " simulations";
	if (distribution.missing > 0)
		footer += ", dont " + std::to_string(distribution.missing) + " " + (style.missingLabel.empty() ? std::string("sans valeur") : style.missingLabel)
			+ " (" + FormatValue(100.0 * distribution.missing / distribution.Total(), 0) + " %) hors courbe";
	footer += ").";
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x);
	ImGui::TextUnformatted(footer.c_str());
	if (!style.explanation.empty()) ImGui::TextUnformatted(style.explanation.c_str());
	ImGui::PopTextWrapPos();
	ImGui::PopStyleColor();
	}

void WMPGDistributionTooltip(const WMPGDistribution& distribution, const WMPGDistributionStyle& style)
	{
	if (distribution.Empty()) return;
	if (ImGui::BeginItemTooltip())
		{
		WMPGDrawDistribution(distribution, style);
		ImGui::EndTooltip();
		}
	}

void WMPGDrawBidCurve(const WMPGBidCurve& curve)
	{
	if (!curve.title.empty()) ImGui::TextUnformatted(curve.title.c_str());
	if (curve.chances.empty()) return;

	const float fontHeight = ImGui::GetTextLineHeight();
	const ImVec2 size(380.0f, 170.0f);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float left = origin.x + ImGui::CalcTextSize("100 %").x + 6.0f;
	const float right = origin.x + size.x - 12.0f;
	const float top = origin.y + fontHeight * 0.5f;
	const float bottom = origin.y + size.y - fontHeight - 6.0f;
	ImDrawList* draw = ImGui::GetWindowDrawList();

	const int lastBid = curve.firstBid + static_cast<int>(curve.chances.size()) - 1;
	auto toX = [&](double bid) { return left + static_cast<float>((bid - curve.firstBid) / (std::max)(1, lastBid - curve.firstBid)) * (right - left); };
	auto toY = [&](double chance) { return bottom - static_cast<float>(chance) * (bottom - top); };
	auto chanceAt = [&](int bid) { return curve.chances[static_cast<std::size_t>(std::clamp(bid, curve.firstBid, lastBid) - curve.firstBid)]; };

	// Graduations : chances tous les 25 %, mises a pas rond entier.
	for (int percent = 0; percent <= 100; percent += 25)
		{
		const float y = toY(percent / 100.0);
		draw->AddLine(ImVec2(left, y), ImVec2(right, y), COLOR_GRID);
		const std::string label = std::to_string(percent) + " %";
		draw->AddText(ImVec2(left - ImGui::CalcTextSize(label.c_str()).x - 4.0f, y - fontHeight * 0.5f), COLOR_AXIS, label.c_str());
		}
	const int tick = (std::max)(1, static_cast<int>(std::ceil(NiceStep((lastBid - curve.firstBid) / 8.0))));
	for (int bid = (curve.firstBid + tick - 1) / tick * tick; bid <= lastBid; bid += tick)
		{
		const float x = toX(bid);
		draw->AddLine(ImVec2(x, top), ImVec2(x, bottom), COLOR_GRID);
		const std::string label = std::to_string(bid);
		draw->AddText(ImVec2(x - ImGui::CalcTextSize(label.c_str()).x * 0.5f, bottom + 3.0f), COLOR_AXIS, label.c_str());
		}
	draw->AddLine(ImVec2(left, bottom), ImVec2(right, bottom), COLOR_AXIS);
	draw->AddLine(ImVec2(left, top), ImVec2(left, bottom), COLOR_AXIS);

	std::vector<ImVec2> points;
	points.reserve(curve.chances.size());
	for (std::size_t i = 0; i < curve.chances.size(); ++i)
		points.push_back(ImVec2(toX(curve.firstBid + static_cast<double>(i)), toY(curve.chances[i])));
	if (points.size() >= 2) draw->AddPolyline(points.data(), static_cast<int>(points.size()), COLOR_CURVE, ImDrawFlags_None, 2.0f);

	// Reperes : mise conseillee, mise maximale.
	auto mark = [&](int bid, ImU32 color)
		{
		const ImVec2 point(toX(std::clamp(bid, curve.firstBid, lastBid)), toY(chanceAt(bid)));
		DashedLine(draw, point.x, point.y, bottom, color);
		draw->AddCircleFilled(point, 4.0f, color);
		};
	const bool showMaximum = curve.maximum > curve.bid;
	if (showMaximum) mark(curve.maximum, COLOR_MEDIAN);
	mark(curve.bid, COLOR_MEAN);

	ImGui::Dummy(size);

	ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR_MEAN), "mise %d : %.0f %%", curve.bid, 100.0 * chanceAt(curve.bid));
	if (showMaximum)
		{
		ImGui::SameLine();
		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(COLOR_MEDIAN), "  max %d : %.0f %%", curve.maximum, 100.0 * chanceAt(curve.maximum));
		}

	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x);
	ImGui::TextUnformatted("Mise en abscisse (a partir de la cote), chances de gagner en ordonnee.");
	if (!curve.explanation.empty()) ImGui::TextUnformatted(curve.explanation.c_str());
	ImGui::PopTextWrapPos();
	ImGui::PopStyleColor();
	}

WMPGDistributionStyle WMPGMatchNoteStyle(const std::string& title)
	{
	WMPGDistributionStyle style;
	style.title = title;
	style.valueLabel = "Ecart de buts";
	style.explanation = "Une barre par ecart de buts. Moyenne, mediane et centiles portent sur la note du match : ecart de buts + ecart de moyenne d'equipe / 4 "
		"(limite a +-0,45 : departage deux matchs au meme ecart sans l'inverser). Fond vert : victoire, rouge : defaite, entre les deux : nul.";
	style.binWidth = 1.0;
	style.resultZones = true;
	return style;
	}
