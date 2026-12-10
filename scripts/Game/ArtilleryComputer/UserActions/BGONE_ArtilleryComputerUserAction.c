class BGONE_ArtilleryComputerUserAction : SCR_ScriptedUserAction
{
	protected SCR_MapEntity m_MapEntity;
	protected bool m_bIsFirstTimeOpened;
	protected SCR_DamageManagerComponent m_DamageComponent;
	protected BGONE_ArtilleryComputerComponent m_eArtilleryComputer;

	//------------------------------------------------------------------------------------------------
	void BGONE_ArtilleryComputerUserAction()
	{
		// Opening the menu is only meaningful from the gunner turret of the same vehicle.
		m_eShownInVehicleState = EUserActionInVehicleState.IN_VEHICLE_TURRET;
		m_bSameVehicleOnly = true;
	}

	//------------------------------------------------------------------------------------------------
	override void Init(IEntity pOwnerEntity, GenericComponent pManagerComponent)
	{
		super.Init(pOwnerEntity, pManagerComponent);

		if (pOwnerEntity)
		{
			m_DamageComponent = SCR_DamageManagerComponent.GetDamageManager(pOwnerEntity);
			m_eArtilleryComputer = BGONE_ArtilleryComputerComponent.Cast(pOwnerEntity.FindComponent(BGONE_ArtilleryComputerComponent));
			if (!m_eArtilleryComputer && pOwnerEntity.GetRootParent())
				m_eArtilleryComputer = BGONE_ArtilleryComputerComponent.Cast(pOwnerEntity.GetRootParent().FindComponent(BGONE_ArtilleryComputerComponent));
		}

		// Delay init so map entity instance is initialized.
		if (GetGame() && GetGame().GetCallqueue())
			GetGame().GetCallqueue().CallLater(DelayedInit, param1: pOwnerEntity);
	}

	//------------------------------------------------------------------------------------------------
	protected void DelayedInit(IEntity owner)
	{
		if (!owner)
			return;

		if (!m_MapEntity)
			m_MapEntity = SCR_MapEntity.GetMapInstance();
	}

	//------------------------------------------------------------------------------------------------
	//! Resolve the map lazily as well: DelayedInit can run before the map entity exists, which
	//! would otherwise leave the action permanently hidden.
	protected SCR_MapEntity ResolveMapEntity()
	{
		if (!m_MapEntity)
			m_MapEntity = SCR_MapEntity.GetMapInstance();

		return m_MapEntity;
	}

	//------------------------------------------------------------------------------------------------
	override bool CanBeShownScript(IEntity user)
	{
		if (!super.CanBeShownScript(user))
			return false;

		if (m_DamageComponent && m_DamageComponent.GetState() == EDamageState.DESTROYED)
			return false;

		if (!ResolveMapEntity() || !m_eArtilleryComputer)
			return false;

		return true;
	}

	//------------------------------------------------------------------------------------------------
	override bool CanBePerformedScript(IEntity user)
	{
		return true;
	}

	//------------------------------------------------------------------------------------------------
	//! Opening the client menu is local; the map click aim request is synced to the server by RPC.
	override bool HasLocalEffectOnlyScript()
	{
		return true;
	}

	//------------------------------------------------------------------------------------------------
	override bool GetActionNameScript(out string outName)
	{
		UIInfo info = GetUIInfo();
		if (info)
		{
			string uiName = info.GetName();
			if (!uiName.IsEmpty())
			{
				outName = uiName;
				return true;
			}
		}

		outName = "Open Artillery Computer";
		return true;
	}

	//------------------------------------------------------------------------------------------------
	override void PerformAction(IEntity pOwnerEntity, IEntity pUserEntity)
	{
		super.PerformAction(pOwnerEntity, pUserEntity);

		if (SCR_PossessingManagerComponent.GetPlayerIdFromControlledEntity(pUserEntity) != SCR_PlayerController.GetLocalPlayerId())
			return;

		SCR_MapEntity mapEntity = ResolveMapEntity();
		if (!m_eArtilleryComputer || !mapEntity)
			return;

		m_eArtilleryComputer.OpenComputer(mapEntity, pUserEntity);
	}
}
