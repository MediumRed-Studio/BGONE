modded enum ChimeraMenuPreset 
{
	MB_ArtilleryComputer
}

// Dedicated map mode so the artillery computer map never reuses (or is mistaken for) the vanilla
// fullscreen map: SCR_MapEntity caches the active config per mode, and FULLSCREEN also wires the
// life-state / player-deleted handlers that soft-lock the interactive artillery map.
modded enum EMapEntityMode
{
	BGONE_ARTILLERY
}

class BGONE_ArtilleryComputerUI: ChimeraMenuBase
{	
	protected ResourceName m_sArtilleryComputerMapConfigPath = "{3C6C98B0E342CAA0}Configs/Map/MapArtilleryComputer.conf";
	
	protected SCR_MapEntity m_MapEntity;	
	
	//------------------------------------------------------------------------------------------------
	override void OnMenuOpen()
	{	
		if (m_MapEntity)
		{	
			MapConfiguration mapConfig = m_MapEntity.SetupMapConfig(EMapEntityMode.BGONE_ARTILLERY, m_sArtilleryComputerMapConfigPath, GetRootWidget());
			m_MapEntity.OpenMap(mapConfig);
		}

		if (!GetGame())
			return;

		InputManager inputMgr = GetGame().GetInputManager();
		if (!inputMgr)
			return;

		inputMgr.AddActionListener("MenuBack", EActionTrigger.DOWN, CloseFromInput);
		inputMgr.AddActionListener("MapEscape", EActionTrigger.DOWN, CloseFromInput);
	}
	
	//------------------------------------------------------------------------------------------------
	override void OnMenuClose()
	{		
		if (GetGame())
		{
			InputManager inputMgr = GetGame().GetInputManager();
			if (inputMgr)
			{
				inputMgr.RemoveActionListener("MenuBack", EActionTrigger.DOWN, CloseFromInput);
				inputMgr.RemoveActionListener("MapEscape", EActionTrigger.DOWN, CloseFromInput);
			}
		}

		if (m_MapEntity)
			m_MapEntity.CloseMap();
	}
		
	//------------------------------------------------------------------------------------------------
	override void OnMenuInit()
	{		
		if (!m_MapEntity)
			m_MapEntity = SCR_MapEntity.GetMapInstance();
	}

	//------------------------------------------------------------------------------------------------
	//! Escape / back always leaves the artillery computer, even when the map tool menu lost focus.
	protected void CloseFromInput()
	{
		Close();
	}
};
