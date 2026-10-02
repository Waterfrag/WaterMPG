#pragma once

#include <string>

class WMPGTokenWindow
	{
	public:
		WMPGTokenWindow() = default;

		bool Draw(bool& open);

		const std::string& GetToken() const { return m_token; }

	private:
		bool CheckToken();

		char m_tokenBuffer[4096] = {};
		std::string m_token;
		std::string m_error;
	};