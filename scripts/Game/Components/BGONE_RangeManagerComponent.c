// Server-authoritative controller for the BGONE Moving Target Range scenario.
//
// Owns the whole range from one entity placed in the world:
//   - 3 moving BTR-70 lanes (close/slow, mid/medium, far/fast) driven by
//     BGONE_VehicleAutoMoveComponent.ConfigureLane(),
//   - 2 static BTR-70 switch targets for VIS Target A -> B transitions,
//   - 6 auto-restocking VIS / PLOS / SACLOS launchers on 3 tables beside the spawn.
//
// Everything runs off a single 1 s CallLater tick (zero per-frame overhead) and
// only on the server; clients receive the spawned vehicles and launchers through
// normal replication.

class BGONE_RangeTargetSlot
{
	ResourceName m_sPrefab;
	vector m_vSpawnPos;
	float m_fYaw;
	bool m_bMoving;
	float m_fSpeed;
	float m_fTravelDistance;
	vector m_vTravelDir;
	IEntity m_eTarget;
	float m_fRespawnAtMs;
	// World time (ms) when this moving target was first seen flipped, -1 when upright.
	float m_fFlippedSinceMs = -1.0;
	// Previous hull queued for deletion; respawn waits until this wreck is gone.
	IEntity m_ePendingWreck;
}

class BGONE_RangeLauncherSlot
{
	ResourceName m_sPrefab;
	vector m_vTablePos;
	float m_fYaw;
	IEntity m_eLauncher;
}

class BGONE_RangeWreckRecord
{
	IEntity m_eWreck;
	float m_fDeleteAtMs;
}

class BGONE_RangeDroppedLauncherRecord
{
	IEntity m_eLauncher;
	float m_fDroppedSinceMs = -1.0;
}

[ComponentEditorProps(category: "GameScripted/Range/BGONE", description: "Server-authoritative controller for the BGONE Moving Target Range")]
class BGONE_RangeManagerComponentClass : ScriptComponentClass
{
}

class BGONE_RangeManagerComponent : ScriptComponent
{
	// Scenario layout -------------------------------------------------------------------------
	static const ResourceName PREFAB_BTR70 = "{C012BB3488BEA0C2}Prefabs/Vehicles/Wheeled/BTR70/BTR70.et";
	static const ResourceName PREFAB_MOVING_BTR70 = "{63B19A40E2F17C01}Prefabs/Range/BGONE_RangeTarget_BTR70.et";
	static const ResourceName PREFAB_LAUNCHER_VIS = "{82C0AFB409A3AE0B}Prefabs/Weapons/Launchers/BGONE_Launcher_VIS.et";
	static const ResourceName PREFAB_LAUNCHER_PLOS = "{E6E70B5FFAC5FEA4}Prefabs/Weapons/Launchers/BGONE_Launcher_PLOS.et";
	static const ResourceName PREFAB_LAUNCHER_SACLOS = "{6DEF77B8CDF7528D}Prefabs/Weapons/Launchers/BGONE_Launcher_SACLOS.et";

	// Tick & lifecycle timing -----------------------------------------------------------------
	static const int TICK_INTERVAL_MS = 1000;
	static const int INITIAL_TICK_DELAY_MS = 1500;
	static const float RESPAWN_DELAY_MS = 5000.0;
	static const float WRECK_DELETE_DELAY_MS = 12000.0;
	// A moving target knocked onto its roof is cleared out and respawned like a destroyed
	// hull once it has stayed flipped for this long.
	static const float FLIPPED_RECOVERY_MS = 5000.0;
	static const float FLIPPED_UP_DOT = 0.35;
	// Loose (detached) launchers are deleted after this long on the ground:
	// spent tubes sooner, still-loaded launchers later.
	static const float DROPPED_SPENT_CLEANUP_MS = 15000.0;
	static const float DROPPED_LOADED_CLEANUP_MS = 60000.0;

	// Spawning --------------------------------------------------------------------------------
	static const float TARGET_SPAWN_HEIGHT = 0.15;
	static const float LAUNCHER_SPAWN_HEIGHT = 1.08;
	static const float INVALID_SURFACE_Y = -10.0;
	static const float RESTOCK_DISTANCE_M = 1.5;
	static const float MIN_RESPAWN_CLEARANCE_M = 12.0;

	protected IEntity m_eOwner;
	protected bool m_bTickRegistered;
	protected ref array<ref BGONE_RangeTargetSlot> m_aTargets;
	protected ref array<ref BGONE_RangeLauncherSlot> m_aLaunchers;
	protected ref array<ref BGONE_RangeWreckRecord> m_aWrecks;
	protected ref array<ref BGONE_RangeDroppedLauncherRecord> m_aDroppedLaunchers;
	protected bool m_bLoggedSpawnFailure;

	//------------------------------------------------------------------------------------------------
	override void OnPostInit(IEntity owner)
	{
		m_eOwner = owner;
		SetEventMask(owner, EntityEvent.INIT);
	}

	//------------------------------------------------------------------------------------------------
	override void EOnInit(IEntity owner)
	{
		m_eOwner = owner;
		if (!Replication.IsServer())
			return;

		BuildTargetSlots();
		BuildLauncherSlots();
		m_aWrecks = new array<ref BGONE_RangeWreckRecord>();
		m_aDroppedLaunchers = new array<ref BGONE_RangeDroppedLauncherRecord>();

		ScriptCallQueue queue = GetGame().GetCallqueue();
		if (queue)
		{
			m_bTickRegistered = true;
			queue.CallLater(BeginTicking, INITIAL_TICK_DELAY_MS, false);
		}
	}

	//------------------------------------------------------------------------------------------------
	//! First tick after the world has settled, then a steady 1 s range cadence.
	protected void BeginTicking()
	{
		ScriptCallQueue queue = GetGame().GetCallqueue();
		if (!queue)
			return;

		queue.CallLater(TickRange, TICK_INTERVAL_MS, true);
	}

	//------------------------------------------------------------------------------------------------
	override void OnDelete(IEntity owner)
	{
		if (m_bTickRegistered && GetGame() && GetGame().GetCallqueue())
		{
			ScriptCallQueue queue = GetGame().GetCallqueue();
			queue.Remove(BeginTicking);
			queue.Remove(TickRange);
			m_bTickRegistered = false;
		}

		super.OnDelete(owner);
	}

	//------------------------------------------------------------------------------------------------
	//! Range layout. Firing line is (10, 1, 240) facing yaw 135; every lane runs
	//! along Normalize(<1, 0, 1>) so the targets cross the field of view broadside.
	protected void BuildTargetSlots()
	{
		m_aTargets = new array<ref BGONE_RangeTargetSlot>();

		vector crossDir = Vector(0.707107, 0.0, 0.707107);

		// Lane 1 - close / slow, ~115 m out, 8 m/s (29 km/h).
		AddTargetSlot(PREFAB_MOVING_BTR70, Vector(48.0, 1.0, 118.0), 45.0, 8.0, 127.0, crossDir);
		// Lane 2 - mid / medium, ~185 m out, 14 m/s (50 km/h).
		AddTargetSlot(PREFAB_MOVING_BTR70, Vector(82.0, 1.0, 52.0), 45.0, 14.0, 170.0, crossDir);
		// Lane 3 - far / fast, ~255 m out, 20 m/s (72 km/h).
		AddTargetSlot(PREFAB_MOVING_BTR70, Vector(148.0, 1.0, 28.0), 45.0, 20.0, 119.0, crossDir);

		// Static switch targets for VIS Target A -> Target B transitions.
		AddTargetSlot(PREFAB_BTR70, Vector(228.0, 1.0, 148.0), 315.0, 0.0, 0.0, vector.Zero);
		AddTargetSlot(PREFAB_BTR70, Vector(206.0, 1.0, 188.0), 315.0, 0.0, 0.0, vector.Zero);
	}

	//------------------------------------------------------------------------------------------------
	protected void AddTargetSlot(ResourceName prefab, vector spawnPos, float yawDeg, float speed, float travelDistance, vector travelDir)
	{
		BGONE_RangeTargetSlot slot = new BGONE_RangeTargetSlot();
		slot.m_sPrefab = prefab;
		slot.m_vSpawnPos = spawnPos;
		slot.m_fYaw = yawDeg;
		slot.m_fSpeed = speed;
		slot.m_fTravelDistance = travelDistance;
		slot.m_vTravelDir = travelDir;
		slot.m_bMoving = speed > 0.0;
		slot.m_fFlippedSinceMs = -1.0;
		m_aTargets.Insert(slot);
	}

	//------------------------------------------------------------------------------------------------
	//! Three tables beside SpawnPoint (7.354, 1, 239.871), two launchers each.
	protected void BuildLauncherSlots()
	{
		m_aLaunchers = new array<ref BGONE_RangeLauncherSlot>();

		// Table 1 - VIS.
		AddLauncherSlot(PREFAB_LAUNCHER_VIS, Vector(10.25, 1.0, 236.85));
		AddLauncherSlot(PREFAB_LAUNCHER_VIS, Vector(10.75, 1.0, 237.15));
		// Table 2 - PLOS.
		AddLauncherSlot(PREFAB_LAUNCHER_PLOS, Vector(11.95, 1.0, 238.55));
		AddLauncherSlot(PREFAB_LAUNCHER_PLOS, Vector(12.45, 1.0, 238.85));
		// Table 3 - SACLOS.
		AddLauncherSlot(PREFAB_LAUNCHER_SACLOS, Vector(13.65, 1.0, 240.25));
		AddLauncherSlot(PREFAB_LAUNCHER_SACLOS, Vector(14.15, 1.0, 240.55));
	}

	//------------------------------------------------------------------------------------------------
	protected void AddLauncherSlot(ResourceName prefab, vector tablePos)
	{
		BGONE_RangeLauncherSlot slot = new BGONE_RangeLauncherSlot();
		slot.m_sPrefab = prefab;
		slot.m_vTablePos = tablePos;
		// Match the 135 deg table yaw so the launchers read as deliberately staged.
		slot.m_fYaw = 135.0;
		m_aLaunchers.Insert(slot);
	}

	//------------------------------------------------------------------------------------------------
	protected void TickRange()
	{
		if (!Replication.IsServer())
			return;

		if (!m_eOwner || m_eOwner.IsDeleted())
			return;

		float nowMs = GetRangeTimeMs();

		ProcessWrecks(nowMs);
		ProcessTargets(nowMs);
		ProcessLaunchers();
		ProcessDroppedLaunchers(nowMs);
	}

	//------------------------------------------------------------------------------------------------
	protected void ProcessWrecks(float nowMs)
	{
		for (int i = m_aWrecks.Count() - 1; i >= 0; i--)
		{
			if (!m_aWrecks[i])
			{
				m_aWrecks.Remove(i);
				continue;
			}

			if (nowMs < m_aWrecks[i].m_fDeleteAtMs)
				continue;

			IEntity wreck = m_aWrecks[i].m_eWreck;
			m_aWrecks.Remove(i);

			if (!wreck || wreck.IsDeleted())
				continue;

			RplComponent rpl = RplComponent.Cast(wreck.FindComponent(RplComponent));
			if (rpl)
				RplComponent.DeleteRplEntity(wreck, false);
			else
				SCR_EntityHelper.DeleteEntityAndChildren(wreck);
		}
	}

	//------------------------------------------------------------------------------------------------
	protected void ProcessTargets(float nowMs)
	{
		foreach (BGONE_RangeTargetSlot slot : m_aTargets)
		{
			if (slot.m_eTarget && slot.m_eTarget.IsDeleted())
				slot.m_eTarget = null;

			if (!slot.m_eTarget)
			{
				if (slot.m_ePendingWreck && slot.m_ePendingWreck.IsDeleted())
					slot.m_ePendingWreck = null;

				// Wait for this lane's own wreck to be deleted (12 s) before
				// respawning, so the fresh hull never drives into it. The
				// respawn time stays based on kill time, so once the wreck
				// clears the lane respawns without an extra dead gap.
				if (slot.m_ePendingWreck)
					continue;

				if (nowMs < slot.m_fRespawnAtMs)
					continue;

				// Do not drop a fresh hull on top of the previous wreck's physics body.
				if (!IsSpawnAreaClear(slot.m_vSpawnPos, MIN_RESPAWN_CLEARANCE_M))
					continue;

				SpawnTarget(slot);
				continue;
			}

			DamageManagerComponent damage = DamageManagerComponent.Cast(slot.m_eTarget.FindComponent(DamageManagerComponent));
			if (!damage || damage.GetState() != EDamageState.DESTROYED)
			{
				// A moving target that physics flipped onto its roof or side can never drive
				// itself back over, so clear it out and respawn it like a destroyed hull.
				if (slot.m_bMoving)
				{
					vector targetMat[4];
					slot.m_eTarget.GetWorldTransform(targetMat);

					if (targetMat[1][1] < FLIPPED_UP_DOT)
					{
						if (slot.m_fFlippedSinceMs < 0.0)
							slot.m_fFlippedSinceMs = nowMs;

						if (nowMs - slot.m_fFlippedSinceMs >= FLIPPED_RECOVERY_MS)
						{
							QueueWreck(slot.m_eTarget, nowMs);
							slot.m_ePendingWreck = slot.m_eTarget;
							slot.m_eTarget = null;
							slot.m_fRespawnAtMs = nowMs + RESPAWN_DELAY_MS;
							slot.m_fFlippedSinceMs = -1.0;
							continue;
						}
					}
					else
					{
						slot.m_fFlippedSinceMs = -1.0;
					}
				}

				continue;
			}

			QueueWreck(slot.m_eTarget, nowMs);
			slot.m_ePendingWreck = slot.m_eTarget;
			slot.m_eTarget = null;
			slot.m_fRespawnAtMs = nowMs + RESPAWN_DELAY_MS;
		}
	}

	//------------------------------------------------------------------------------------------------
	protected void SpawnTarget(BGONE_RangeTargetSlot slot)
	{
		slot.m_eTarget = SpawnRangeEntity(slot.m_sPrefab, slot.m_vSpawnPos, slot.m_fYaw, TARGET_SPAWN_HEIGHT);
		slot.m_fFlippedSinceMs = -1.0;
		if (!slot.m_eTarget)
			return;

		if (!slot.m_bMoving)
			return;

		BGONE_VehicleAutoMoveComponent autoMove = BGONE_VehicleAutoMoveComponent.Cast(slot.m_eTarget.FindComponent(BGONE_VehicleAutoMoveComponent));
		if (!autoMove)
			return;

		autoMove.ConfigureLane(slot.m_vSpawnPos, slot.m_vTravelDir, slot.m_fSpeed, slot.m_fTravelDistance);
	}

	//------------------------------------------------------------------------------------------------
	protected void QueueWreck(IEntity wreck, float nowMs)
	{
		BGONE_RangeWreckRecord record = new BGONE_RangeWreckRecord();
		record.m_eWreck = wreck;
		record.m_fDeleteAtMs = nowMs + WRECK_DELETE_DELAY_MS;
		m_aWrecks.Insert(record);
	}

	//------------------------------------------------------------------------------------------------
	//! Keep every table stocked: a launcher that vanished, was picked up (parented)
	//! or was knocked more than RESTOCK_DISTANCE_M away is replaced in place.
	protected void ProcessLaunchers()
	{
		foreach (BGONE_RangeLauncherSlot slot : m_aLaunchers)
		{
			vector spawnPos = GetLauncherSpawnPos(slot.m_vTablePos);

			if (slot.m_eLauncher && !slot.m_eLauncher.IsDeleted() && slot.m_eLauncher.GetParent() == null)
			{
				if (vector.Distance(slot.m_eLauncher.GetOrigin(), spawnPos) <= RESTOCK_DISTANCE_M)
					continue;
			}

			// The previous launcher is being detached from this slot (picked up,
			// knocked away, or gone): track it for dropped-launcher cleanup.
			if (slot.m_eLauncher && !slot.m_eLauncher.IsDeleted())
				TrackDetachedLauncher(slot.m_eLauncher);

			slot.m_eLauncher = SpawnRangeEntity(slot.m_sPrefab, slot.m_vTablePos, slot.m_fYaw, LAUNCHER_SPAWN_HEIGHT);
		}
	}

	//------------------------------------------------------------------------------------------------
	protected void TrackDetachedLauncher(IEntity launcher)
	{
		if (!launcher || launcher.IsDeleted())
			return;

		if (!m_aDroppedLaunchers)
			m_aDroppedLaunchers = new array<ref BGONE_RangeDroppedLauncherRecord>();

		foreach (BGONE_RangeDroppedLauncherRecord record : m_aDroppedLaunchers)
		{
			if (record && record.m_eLauncher == launcher)
				return;
		}

		BGONE_RangeDroppedLauncherRecord newRecord = new BGONE_RangeDroppedLauncherRecord();
		newRecord.m_eLauncher = launcher;
		newRecord.m_fDroppedSinceMs = -1.0;
		m_aDroppedLaunchers.Insert(newRecord);
	}

	//------------------------------------------------------------------------------------------------
	//! Delete launchers abandoned loose on the ground (spent tubes sooner than
	//! loaded ones). A held/carried launcher (parented) is never deleted.
	protected void ProcessDroppedLaunchers(float nowMs)
	{
		if (!m_aDroppedLaunchers)
			return;

		for (int i = m_aDroppedLaunchers.Count() - 1; i >= 0; i--)
		{
			BGONE_RangeDroppedLauncherRecord record = m_aDroppedLaunchers[i];
			if (!record || !record.m_eLauncher || record.m_eLauncher.IsDeleted())
			{
				m_aDroppedLaunchers.RemoveOrdered(i);
				continue;
			}

			IEntity launcher = record.m_eLauncher;

			// Held or carried by a player (or mounted): never delete, restart the clock.
			if (launcher.GetParent() != null)
			{
				record.m_fDroppedSinceMs = -1.0;
				continue;
			}

			// Defensive guard: still assigned to a table slot, not dropped.
			bool bAssigned = false;
			foreach (BGONE_RangeLauncherSlot slot : m_aLaunchers)
			{
				if (slot.m_eLauncher == launcher)
					bAssigned = true;
			}

			if (bAssigned)
			{
				m_aDroppedLaunchers.RemoveOrdered(i);
				continue;
			}

			if (record.m_fDroppedSinceMs < 0.0)
				record.m_fDroppedSinceMs = nowMs;

			float timeoutMs = DROPPED_LOADED_CLEANUP_MS;
			if (IsLauncherSpent(launcher))
				timeoutMs = DROPPED_SPENT_CLEANUP_MS;

			if (nowMs - record.m_fDroppedSinceMs >= timeoutMs)
			{
				m_aDroppedLaunchers.RemoveOrdered(i);

				RplComponent rpl = RplComponent.Cast(launcher.FindComponent(RplComponent));
				if (rpl)
					RplComponent.DeleteRplEntity(launcher, false);
				else
					SCR_EntityHelper.DeleteEntityAndChildren(launcher);
			}
		}
	}

	//------------------------------------------------------------------------------------------------
	protected bool IsLauncherSpent(IEntity launcher)
	{
		if (!launcher)
			return false;

		BaseWeaponComponent weapon = BaseWeaponComponent.Cast(launcher.FindComponent(BaseWeaponComponent));
		if (!weapon)
			return false;

		BaseMuzzleComponent muzzle = weapon.GetCurrentMuzzle();
		if (!muzzle)
			return false;

		return !muzzle.IsCurrentBarrelChambered() && muzzle.GetAmmoCount() <= 0;
	}

	//------------------------------------------------------------------------------------------------
	protected bool IsSpawnAreaClear(vector pos, float clearance)
	{
		float clearanceSq = clearance * clearance;

		foreach (BGONE_RangeWreckRecord record : m_aWrecks)
		{
			if (!record || !record.m_eWreck || record.m_eWreck.IsDeleted())
				continue;

			if (vector.DistanceSq(record.m_eWreck.GetOrigin(), pos) < clearanceSq)
				return false;
		}

		return true;
	}

	//------------------------------------------------------------------------------------------------
	protected vector GetLauncherSpawnPos(vector tablePos)
	{
		BaseWorld world = GetGame().GetWorld();
		if (!world)
			return tablePos;

		float surfaceY = world.GetSurfaceY(tablePos[0], tablePos[2]);
		if (surfaceY < INVALID_SURFACE_Y)
			surfaceY = tablePos[1];

		return Vector(tablePos[0], surfaceY + LAUNCHER_SPAWN_HEIGHT, tablePos[2]);
	}

	//------------------------------------------------------------------------------------------------
	protected IEntity SpawnRangeEntity(ResourceName prefab, vector pos, float yawDeg, float heightOffset)
	{
		BaseWorld world = GetGame().GetWorld();
		if (!world)
			return null;

		Resource res = Resource.Load(prefab);
		if (!res || !res.IsValid())
		{
			if (!m_bLoggedSpawnFailure)
			{
				m_bLoggedSpawnFailure = true;
				Print(string.Format("BGONE_RangeManager: failed to load prefab %1", prefab));
			}

			return null;
		}

		float surfaceY = world.GetSurfaceY(pos[0], pos[2]);
		if (surfaceY < INVALID_SURFACE_Y)
			surfaceY = pos[1];

		EntitySpawnParams params = new EntitySpawnParams();
		params.TransformMode = ETransformMode.WORLD;
		Math3D.AnglesToMatrix(Vector(yawDeg, 0.0, 0.0), params.Transform);
		params.Transform[3] = Vector(pos[0], surfaceY + heightOffset, pos[2]);

		return GetGame().SpawnEntityPrefab(res, world, params);
	}

	//------------------------------------------------------------------------------------------------
	protected float GetRangeTimeMs()
	{
		BaseWorld world = GetGame().GetWorld();
		if (!world)
			return 0.0;

		return world.GetWorldTime();
	}
}
