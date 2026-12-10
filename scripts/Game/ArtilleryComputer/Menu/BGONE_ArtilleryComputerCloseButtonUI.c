class BGONE_ArtilleryComputerCloseButtonUI : SCR_MapUIBaseComponent
{
	protected SCR_MapToolEntry m_ToolMenuEntry;

	//------------------------------------------------------------------------------------------------
	protected void UnbindToolMenuEntry()
	{
		if (!m_ToolMenuEntry)
			return;

		if (m_ToolMenuEntry.m_OnClick)
			m_ToolMenuEntry.m_OnClick.Remove(CloseMap);

		m_ToolMenuEntry = null;
	}

	//------------------------------------------------------------------------------------------------
	protected void CloseMap()
	{
		if (!GetGame())
			return;

		MenuManager menuMgr = GetGame().GetMenuManager();
		if (menuMgr)
			menuMgr.CloseMenuByPreset(ChimeraMenuPreset.MB_ArtilleryComputer);
	}

	//------------------------------------------------------------------------------------------------
	//! Registers (once) and re-arms the cancel button. The map component instance survives between
	//! map opens, and the tool menu rebuilds its buttons on every open, so the click binding must be
	//! restored each time instead of only from Init().
	protected void RegisterToolMenuEntry()
	{
		if (!m_MapEntity)
			return;

		SCR_MapToolMenuUI toolMenu = SCR_MapToolMenuUI.Cast(m_MapEntity.GetMapUIComponent(SCR_MapToolMenuUI));
		if (!toolMenu)
			return;

		if (!m_ToolMenuEntry)
			m_ToolMenuEntry = toolMenu.RegisterToolMenuEntry(SCR_MapToolMenuUI.s_sToolMenuIcons, "cancel", 2);

		if (!m_ToolMenuEntry)
			return;

		// Remove-then-insert keeps this idempotent without duplicating the handler.
		if (m_ToolMenuEntry.m_OnClick)
		{
			m_ToolMenuEntry.m_OnClick.Remove(CloseMap);
			m_ToolMenuEntry.m_OnClick.Insert(CloseMap);
		}

		m_ToolMenuEntry.SetEnabled(true);
	}

	//------------------------------------------------------------------------------------------------
	override void Init()
	{
		RegisterToolMenuEntry();
	}

	//------------------------------------------------------------------------------------------------
	override void OnMapOpen(MapConfiguration config)
	{
		super.OnMapOpen(config);
		RegisterToolMenuEntry();
	}

	//------------------------------------------------------------------------------------------------
	void ~BGONE_ArtilleryComputerCloseButtonUI()
	{
		UnbindToolMenuEntry();
	}
}
