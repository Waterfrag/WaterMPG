#pragma once

#include <string>

// Saisie du token MPG. La fenetre ne verifie rien elle-meme : Draw() renvoie
// true quand l'utilisateur valide, l'application tente alors la connexion et
// signale un echec via SetError().
class WMPGTokenWindow
	{
	public:
		WMPGTokenWindow() = default;

		bool Draw();

		std::string GetToken() const { return m_tokenBuffer; }

		void SetError(const std::string& error) { m_error = error; }

	private:
		char m_tokenBuffer[4096] = {};
		std::string m_error;
	};
