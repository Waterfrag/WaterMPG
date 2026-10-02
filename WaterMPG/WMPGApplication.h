#pragma once

#include <WUIApplication.h>
#include <WUIDockLayout.h>
#include <WUFileDialog.h>
#include "WMPGTokenWindow.h"

class WMPGApplication : public Water::WUIApplication
	{
	public:
		WMPGApplication();

		bool Create();
		int Run();
		void Recalculate();

	private:
		void Draw();
		void DrawMenu();
		void SetupLayout();

		Water::WUIDockLayout m_layout;
		WMPGTokenWindow m_tokenWindow;

		bool m_showTokenWindow;
		std::string m_token;
	};