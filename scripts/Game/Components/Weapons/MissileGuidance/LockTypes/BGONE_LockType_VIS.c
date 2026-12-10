
[BaseContainerProps()]
class BGONE_LockType_VIS : BGONE_LockType_Base
{
	[Attribute("1000", UIWidgets.Slider, "Max LockOn Range", "0 10000 1", category: "BGONE")]
	protected int m_iMaxLockOnRange;

	[Attribute("3", UIWidgets.Slider, "Time To Aquire LockOn", "0 10 1", category: "BGONE")]
	protected int m_iLockOnTime;

	[Attribute(uiwidget: UIWidgets.ComboBox, desc: "Empty = ALL. Unit type(s) to lock (Unit type is set in the workbench in the PerceivableComponent)", enums: ParamEnumArray.FromEnum(EAIUnitType), category: "BGONE")]
	protected ref array<EAIUnitType> m_eUnitTypesToLock;

	[Attribute("0", UIWidgets.Slider, "Maintain Lock After Launching A Missile", category: "BGONE")]
	protected bool m_bKeepLockAfterFired;

	[Attribute(defvalue: "{BF22E0769628374D}UI/layouts/BGONE_VIS_SeekBox.layout", category: "BGONE")]
	protected ResourceName m_sLockOnLayout;

	// Idle search box, symmetric with the fallback scan grid in ScanForTarget (+-4 deg yaw, +-2 deg pitch).
	protected static const float SEARCH_HALF_YAW_DEG = 4.0;
	protected static const float SEARCH_HALF_PITCH_DEG = 2.0;
	// Padding drawn around the projected hull box, in reference-resolution pixels.
	protected static const float BOX_PADDING_PX = 8.0;
	// Smallest box we ever draw, so a distant target still reads as a targetable box.
	protected static const float MIN_BOX_SIZE_PX = 48.0;
	// Extra box around the target used as the acquire start when the search box cannot be projected.
	protected static const float ACQUIRE_START_PADDING_PX = 120.0;
	// Corner bracket size as a fraction of the shortest box side, clamped to a readable range.
	protected static const float CORNER_SIZE_RATIO = 0.35;
	protected static const float MIN_CORNER_SIZE_PX = 16.0;
	protected static const float MAX_CORNER_SIZE_PX = 48.0;

	protected ref BGONE_TargetData m_cTargetDataVIS;

	protected float m_fNextScanTime = 0;
	protected float m_fScanInterval = 500;
	protected IEntity lastTarget;
	protected IEntity lockingTarget;
	protected float m_fLockAquireingDuration;
	protected WeaponSoundComponent m_eSoundComponent;
	protected AudioHandle m_eLockAudioHandle;
	protected Widget m_wDisplay;

	protected ref TraceParam m_TraceParam;
	protected ref array<IEntity> m_aTraceExclude;
	protected IEntity m_eTraceSelfRoot;
	protected ref array<ref Shape> m_aDbgCollisionShapes;

	//------------------------------------------------------------------------------------------------
	void BGONE_LockType_VIS()
	{
		m_eLockAudioHandle = AudioHandle.Invalid;
		m_TraceParam = new TraceParam();
		m_aTraceExclude = {};
	}

	//------------------------------------------------------------------------------------------------
	override void InitLockType(IEntity launcher)
	{
		super.InitLockType(launcher);
		m_eLockAudioHandle = AudioHandle.Invalid;
		if (!m_eSoundComponent && m_eLauncher)
			m_eSoundComponent = WeaponSoundComponent.Cast(m_eLauncher.FindComponent(WeaponSoundComponent));

		if (!m_TraceParam)
			m_TraceParam = new TraceParam();

		if (!m_aTraceExclude)
			m_aTraceExclude = {};

		m_aDbgCollisionShapes = new array<ref Shape>();
	}

	//------------------------------------------------------------------------------------------------
	override void StartLock()
	{
		ScriptCallQueue queue = GetGame().GetCallqueue();
		if (queue)
			queue.Remove(StopLock);

		super.StartLock();

		m_cTargetDataVIS = new BGONE_TargetData();
		lastTarget = null;
		lockingTarget = null;
		m_fNextScanTime = 0;
	}

	//------------------------------------------------------------------------------------------------
	override BGONE_LockingData_BASE UpdateLock(float timeSlice)
	{
		if (!super.UpdateLock(timeSlice))
			return null;

		BaseWorld world = GetGame().GetWorld();
		float worldTime = 0;
		if (world)
			worldTime = world.GetWorldTime();

		IEntity previousTarget = lastTarget;
		lockingTarget = null;

		if (worldTime >= m_fNextScanTime)
		{
			m_fNextScanTime = worldTime + m_fScanInterval;
			lockingTarget = ScanForTarget(previousTarget);
		}
		else
		{
			lockingTarget = previousTarget;
		}

		// Lost target or none found.
		if (!lockingTarget)
		{
			if (previousTarget)
				LockLost();
		}
		else
		{
			if (lockingTarget == previousTarget)
			{
				if (m_iLockOnTime > 0)
					m_eLockingData.lockingProgress = Math.Clamp(m_eLockingData.lockingProgress + (timeSlice / m_iLockOnTime) * 100.0, 0.0, 100.0);
				else
					m_eLockingData.lockingProgress = 100.0;

				m_eLockingData.lockingPos = GetAimPoint(lockingTarget);

				if (m_eLockingData.lockingProgress >= 100.0 && m_cTargetDataVIS && !m_cTargetDataVIS.targetRplId.IsValid())
				{
					m_cTargetDataVIS.targetRplId = BGONE_TargetData.ResolveEntityRplId(lockingTarget);
					LockAquired(m_eLockingData);
				}
			}
			else
			{
				// Newly acquired or switched target: clear any stale RplId from the previous target.
				m_cTargetDataVIS = new BGONE_TargetData();
				m_eLockingData.lockingProgress = 0.0;
				m_eLockingData.lockingPos = GetAimPoint(lockingTarget);
				LockStartAquire(m_eLockingData);
			}
		}

		lastTarget = lockingTarget;
		DisplayOrUpdateLockonWidget();

		return m_eLockingData;
	}

	//------------------------------------------------------------------------------------------------
	protected vector GetAimPoint(IEntity target)
	{
		if (!target)
			return vector.Zero;

		Physics phys = target.GetPhysics();
		vector centerOfMass = vector.Zero;
		if (phys)
			centerOfMass = phys.GetCenterOfMass();

		if (centerOfMass == vector.Zero)
			return target.GetOrigin() + vector.Up;

		return target.CoordToParent(centerOfMass);
	}

	//------------------------------------------------------------------------------------------------
	protected IEntity ScanForTarget(IEntity previousTarget)
	{
		array<vector> dirAndPos = GetAimDirAndPosOfLauncher(m_eLauncher);
		if (!dirAndPos || dirAndPos.Count() < 2)
			return null;

		vector currentDir = dirAndPos[0];
		vector aimFrom = dirAndPos[1];
		if (currentDir.LengthSq() < 0.0001)
			return null;

		currentDir.Normalize();

		// 1. Direct centerline trace first (fast 1-trace path and clean target switching).
		vector aimTo = aimFrom + currentDir * (float)m_iMaxLockOnRange;
		IEntity directHit = TraceLOS(aimFrom, aimTo);
		if (directHit)
			return directHit;

		// 1b. Tight 0.5 deg micro-cross around centerline so near-center targets switch cleanly
		// even if previousTarget is still within the 0.3 rad tracking cone.
		vector baseAngles = currentDir.VectorToAngles();
		float basePitch = Math.MapAngle(baseAngles[1]);
		float microYaw[4] = {-0.5, 0.5, 0.0, 0.0};
		float microPitch[4] = {0.0, 0.0, -0.5, 0.5};
		for (int m = 0; m < 4; m++)
		{
			vector microAngles = Vector(baseAngles[0] + microYaw[m], Math.Clamp(basePitch + microPitch[m], -89.0, 89.0), 0.0);
			vector microTo = aimFrom + microAngles.AnglesToVector() * (float)m_iMaxLockOnRange;
			IEntity microHit = TraceLOS(aimFrom, microTo);
			if (microHit)
				return microHit;
		}

		// 2. Track previousTarget within range and seeker cone (~17 deg / 0.3 rad).
		if (previousTarget)
		{
			vector prevAimTo = GetAimPoint(previousTarget);
			float distToPrev = vector.Distance(aimFrom, prevAimTo);
			if (distToPrev <= m_iMaxLockOnRange && distToPrev > 0.01)
			{
				vector toPrevDir = vector.Direction(aimFrom, prevAimTo).Normalized();
				float dot = Math.Clamp(vector.Dot(currentDir, toPrevDir), -1.0, 1.0);
				if (Math.Acos(dot) <= 0.3)
				{
					float relAngleRad = toPrevDir.ToYaw() * Math.DEG2RAD;
					float cosAngle = Math.Cos(relAngleRad);
					float sinAngle = Math.Sin(relAngleRad);

					for (float xOff = -2.5; xOff <= 2.5; xOff += 0.5)
					{
						for (float yOff = -1.0; yOff <= 2.0; yOff += 0.5)
						{
							vector testPos = previousTarget.CoordToParent(Vector(xOff * -cosAngle, yOff, xOff * sinAngle));
							IEntity prevHit = TraceLOS(aimFrom, testPos);
							if (prevHit)
								return prevHit;
						}
					}

					return null;
				}
			}
		}

		// 3. Fallback grid scan around currentDir.
		for (float gx = -4.0; gx <= 4.0; gx += 0.5)
		{
			for (float gy = -2.0; gy <= 2.0; gy += 0.5)
			{
				vector scanAngles = Vector(baseAngles[0] + gx, Math.Clamp(basePitch + gy, -89.0, 89.0), 0.0);
				vector testPos = aimFrom + scanAngles.AnglesToVector() * (float)m_iMaxLockOnRange;
				IEntity gridHit = TraceLOS(aimFrom, testPos);
				if (gridHit)
					return gridHit;
			}
		}

		return null;
	}

	//------------------------------------------------------------------------------------------------
	protected bool FilterSelfEntity(IEntity ent)
	{
		if (!ent)
			return false;

		if (m_eLauncher && (ent == m_eLauncher || ent.GetRootParent() == m_eLauncher))
			return false;

		if (m_eTraceSelfRoot && (ent == m_eTraceSelfRoot || ent.GetRootParent() == m_eTraceSelfRoot))
			return false;

		return true;
	}

	//------------------------------------------------------------------------------------------------
	protected IEntity TraceLOS(vector from, vector to)
	{
		if (!m_eLauncher)
			return null;

		BaseWorld world = GetGame().GetWorld();
		if (!world)
			return null;

		if (!m_TraceParam)
			m_TraceParam = new TraceParam();

		if (!m_aTraceExclude)
			m_aTraceExclude = {};

		m_eTraceSelfRoot = m_eLauncher.GetRootParent();
		m_aTraceExclude.Clear();
		m_aTraceExclude.Insert(m_eLauncher);
		if (m_eTraceSelfRoot && m_eTraceSelfRoot != m_eLauncher)
			m_aTraceExclude.Insert(m_eTraceSelfRoot);

		m_TraceParam.Start = from;
		m_TraceParam.End = to;
		m_TraceParam.LayerMask = EPhysicsLayerDefs.Projectile;
		// Without ANY_CONTACT TraceMove returns the nearest hit; ANY_CONTACT can hit a
		// vehicle behind an intervening wall/hill instead of the nearest obstruction.
		m_TraceParam.Flags = TraceFlags.WORLD | TraceFlags.ENTS;
		m_TraceParam.Exclude = null;
		m_TraceParam.ExcludeArray = m_aTraceExclude;
		m_TraceParam.TraceEnt = null;

		world.TraceMove(m_TraceParam, FilterSelfEntity);
		if (!m_TraceParam.TraceEnt)
			return null;

		return CheckUnitType(m_TraceParam.TraceEnt);
	}

	//------------------------------------------------------------------------------------------------
	protected IEntity CheckUnitType(IEntity ent)
	{
		if (!ent)
			return null;

		IEntity launcherRoot = null;
		if (m_eLauncher)
			launcherRoot = m_eLauncher.GetRootParent();

		// Walk up parent hierarchy so hitting a vehicle wheel/turret/door sub-entity resolves the vehicle,
		// while never locking onto the launcher, shooter, or shooter's own vehicle.
		IEntity cur = ent;
		while (cur)
		{
			if (cur == m_eLauncher || (launcherRoot && cur == launcherRoot))
				return null;

			PerceivableComponent perceivableComp = PerceivableComponent.Cast(cur.FindComponent(PerceivableComponent));
			if (perceivableComp)
			{
				bool typeAllowed = (!m_eUnitTypesToLock || m_eUnitTypesToLock.IsEmpty() || m_eUnitTypesToLock.Contains(perceivableComp.GetUnitType()));
				if (typeAllowed && BGONE_TargetData.ResolveEntityRplId(cur).IsValid())
				{
					DamageManagerComponent damageMgr = DamageManagerComponent.Cast(cur.FindComponent(DamageManagerComponent));
					if (damageMgr && damageMgr.GetState() == EDamageState.DESTROYED)
						return null;

					return cur;
				}
			}

			cur = cur.GetParent();
		}

		return null;
	}

	//------------------------------------------------------------------------------------------------
	override BGONE_TargetData GetCurrentTargetData()
	{
		if (!m_cTargetDataVIS)
			m_cTargetDataVIS = new BGONE_TargetData();

		// Unguided fire (never locked, or fired mid-acquisition): seed the aim point
		// along the launcher's current aim so DIR flies straight and TOP lofts toward
		// a real point instead of a zero target. The VIS seeker returns early while
		// targetRplId is invalid, preserving this seeded position.
		if (!m_cTargetDataVIS.targetRplId.IsValid() && m_cTargetDataVIS.targetPosition == vector.Zero)
		{
			array<vector> dirAndPos = GetAimDirAndPosOfLauncher(m_eLauncher);
			if (dirAndPos && dirAndPos.Count() >= 2 && dirAndPos[0].LengthSq() > 0.0001)
				m_cTargetDataVIS.targetPosition = dirAndPos[1] + dirAndPos[0].Normalized() * (float)m_iMaxLockOnRange;
		}

		// Launcher fired
		if (!m_bKeepLockAfterFired)
		{
			ScriptCallQueue queue = GetGame().GetCallqueue();
			if (queue)
			{
				queue.Remove(StopLock);
				queue.CallLater(StopLock, 10, false);
			}
		}

		return m_cTargetDataVIS;
	}

	//------------------------------------------------------------------------------------------------
	override void StopLock()
	{
		ScriptCallQueue queue = GetGame().GetCallqueue();
		if (queue)
			queue.Remove(StopLock);

		super.StopLock();
		LockLost();
	}

	//------------------------------------------------------------------------------------------------
	override void OnCleanup()
	{
		StopLock();
		TerminateLockOnAudio();
	}

	//------------------------------------------------------------------------------------------------
	override IEntity GetLockedTargetEntity()
	{
		return lastTarget;
	}

	//------------------------------------------------------------------------------------------------
	RplId GetLockedTargetRplId()
	{
		if (!m_cTargetDataVIS)
			return RplId.Invalid();

		return m_cTargetDataVIS.targetRplId;
	}

	//------------------------------------------------------------------------------------------------
	override protected void LockStartAquire(BGONE_LockingData_BASE lockingData)
	{
		super.LockStartAquire(lockingData);
	}

	//------------------------------------------------------------------------------------------------
	override protected void LockAquired(BGONE_LockingData_BASE lockingData)
	{
		super.LockAquired(lockingData);
	}

	//------------------------------------------------------------------------------------------------
	override protected void LockLost()
	{
		TerminateLockOnAudio();

		if (m_wDisplay)
		{
			m_wDisplay.RemoveFromHierarchy();
			m_wDisplay = null;
		}
		lockingTarget = null;
		lastTarget = null;
		if (m_eLockingData)
		{
			m_eLockingData.lockingPos = vector.Zero;
			m_eLockingData.lockingProgress = 0.0;
		}
		m_cTargetDataVIS = new BGONE_TargetData();
		super.LockLost();
	}

	//------------------------------------------------------------------------------------------------
	override void PlayLockOnAuido(float lockingProgress)
	{
		if (!m_eSoundComponent)
			return;

		m_eSoundComponent.SetSignalValueStr("LockingState", lockingProgress);
		if (m_eLockAudioHandle != AudioHandle.Invalid)
			m_eSoundComponent.Terminate(m_eLockAudioHandle);
		m_eLockAudioHandle = m_eSoundComponent.SoundEvent("SOUND_LOCKON_DEFAULT");
	}

	//------------------------------------------------------------------------------------------------
	override void TerminateLockOnAudio()
	{
		if (!m_eSoundComponent)
			return;

		if (m_eLockAudioHandle != AudioHandle.Invalid)
		{
			m_eSoundComponent.Terminate(m_eLockAudioHandle);
			m_eLockAudioHandle = AudioHandle.Invalid;
		}
	}

	//------------------------------------------------------------------------------------------------
	protected void DisplayOrUpdateLockonWidget()
	{
		if (!m_eLauncher || !m_eLockingData)
			return;

		BaseWorld launcherWorld = m_eLauncher.GetWorld();
		if (!launcherWorld)
			return;

		WorkspaceWidget workspace = GetGame().GetWorkspace();
		if (!workspace)
			return;

		if (!m_wDisplay)
			m_wDisplay = workspace.CreateWidgets(m_sLockOnLayout);
		if (!m_wDisplay)
			return;

		WorkspaceWidget displayWorkspace = m_wDisplay.GetWorkspace();
		if (!displayWorkspace)
			return;

		Widget gateTL = m_wDisplay.FindWidget("TL");
		Widget gateTR = m_wDisplay.FindWidget("TR");
		Widget gateBL = m_wDisplay.FindWidget("BL");
		Widget gateBR = m_wDisplay.FindWidget("BR");
		SizeLayoutWidget lockCross = SizeLayoutWidget.Cast(m_wDisplay.FindAnyWidget("Cross"));
		if (!gateTL || !gateTR || !gateBL || !gateBR || !lockCross)
			return;

		vector margins = vector.Zero;

		// GetBounds already returns the hull box in the target's local space, so no extra
		// aim-point offset may be added on top of it or the box drifts off the vehicle.
		vector boundsMin = vector.Zero;
		vector boundsMax = vector.Zero;
		bool hasTargetBounds = false;
		if (lockingTarget)
			hasTargetBounds = WorldToScreenBounds(boundsMin, boundsMax, displayWorkspace, launcherWorld, margins);

		// Compute search-box corner positions in reference resolution (ProjWorldToScreen already returns reference space).
		array<vector> dirAndPos = GetAimDirAndPosOfLauncher(m_eLauncher);
		bool hasConstraints = false;
		vector tlScreen = vector.Zero;
		vector brScreen = vector.Zero;
		float searchLeft = 0.0;
		float searchTop = 0.0;
		float searchRight = 0.0;
		float searchBottom = 0.0;
		if (dirAndPos && dirAndPos.Count() >= 2 && dirAndPos[0].LengthSq() > 0.0001)
		{
			vector currentDir = dirAndPos[0].Normalized();
			vector aimFrom = dirAndPos[1];
			vector baseAngles = currentDir.VectorToAngles();
			float basePitch = Math.MapAngle(baseAngles[1]);

			vector tlAngles = Vector(baseAngles[0] - SEARCH_HALF_YAW_DEG, Math.Clamp(basePitch + SEARCH_HALF_PITCH_DEG, -89.0, 89.0), 0.0);
			vector brAngles = Vector(baseAngles[0] + SEARCH_HALF_YAW_DEG, Math.Clamp(basePitch - SEARCH_HALF_PITCH_DEG, -89.0, 89.0), 0.0);

			vector tlPos = aimFrom + tlAngles.AnglesToVector() * (float)m_iMaxLockOnRange;
			vector brPos = aimFrom + brAngles.AnglesToVector() * (float)m_iMaxLockOnRange;

			tlScreen = displayWorkspace.ProjWorldToScreen(tlPos, launcherWorld);
			brScreen = displayWorkspace.ProjWorldToScreen(brPos, launcherWorld);
			hasConstraints = (tlScreen[2] > 0.0 && brScreen[2] > 0.0);

			if (hasConstraints)
			{
				// Normalize the corners so the box can never invert on a distant or pitched target.
				searchLeft = Math.Min(tlScreen[0], brScreen[0]);
				searchRight = Math.Max(tlScreen[0], brScreen[0]);
				searchTop = Math.Min(tlScreen[1], brScreen[1]);
				searchBottom = Math.Max(tlScreen[1], brScreen[1]);
			}
		}

		// Padded target box, never smaller than MIN_BOX_SIZE_PX and centred on the projection.
		float targetLeft = 0.0;
		float targetTop = 0.0;
		float targetRight = 0.0;
		float targetBottom = 0.0;
		if (hasTargetBounds)
		{
			targetLeft = boundsMin[0] - BOX_PADDING_PX;
			targetTop = boundsMin[1] - BOX_PADDING_PX;
			targetRight = boundsMax[0] + BOX_PADDING_PX;
			targetBottom = boundsMax[1] + BOX_PADDING_PX;

			float targetCenterX = (targetLeft + targetRight) * 0.5;
			float targetCenterY = (targetTop + targetBottom) * 0.5;
			if (targetRight - targetLeft < MIN_BOX_SIZE_PX)
			{
				targetLeft = targetCenterX - MIN_BOX_SIZE_PX * 0.5;
				targetRight = targetCenterX + MIN_BOX_SIZE_PX * 0.5;
			}

			if (targetBottom - targetTop < MIN_BOX_SIZE_PX)
			{
				targetTop = targetCenterY - MIN_BOX_SIZE_PX * 0.5;
				targetBottom = targetCenterY + MIN_BOX_SIZE_PX * 0.5;
			}
		}

		float lerp = Math.Clamp(m_eLockingData.lockingProgress / 80.0, 0.0, 1.0);
		bool showGates = false;
		float boxLeft = 0.0;
		float boxTop = 0.0;
		float boxRight = 0.0;
		float boxBottom = 0.0;

		if (hasTargetBounds)
		{
			// Grow out of the live search box (or a generous box around the target when the
			// aim direction cannot be projected) and close onto the hull as the lock builds.
			float fromLeft = targetLeft - ACQUIRE_START_PADDING_PX;
			float fromTop = targetTop - ACQUIRE_START_PADDING_PX;
			float fromRight = targetRight + ACQUIRE_START_PADDING_PX;
			float fromBottom = targetBottom + ACQUIRE_START_PADDING_PX;
			if (hasConstraints)
			{
				fromLeft = searchLeft;
				fromTop = searchTop;
				fromRight = searchRight;
				fromBottom = searchBottom;
			}

			boxLeft = Math.Lerp(fromLeft, targetLeft, lerp);
			boxTop = Math.Lerp(fromTop, targetTop, lerp);
			boxRight = Math.Lerp(fromRight, targetRight, lerp);
			boxBottom = Math.Lerp(fromBottom, targetBottom, lerp);
			showGates = true;
		}
		else if (hasConstraints)
		{
			// Idle scanner: the box is the seeker's search area.
			boxLeft = searchLeft;
			boxTop = searchTop;
			boxRight = searchRight;
			boxBottom = searchBottom;
			showGates = true;
		}

		gateTL.SetVisible(showGates);
		gateTR.SetVisible(showGates);
		gateBL.SetVisible(showGates);
		gateBR.SetVisible(showGates);

		if (showGates)
		{
			// Behind-camera or far off-screen corners can project to absurd coordinates,
			// so keep every edge inside the reference viewport before drawing anything.
			float viewWidth = displayWorkspace.DPIUnscale(displayWorkspace.GetWidth());
			float viewHeight = displayWorkspace.DPIUnscale(displayWorkspace.GetHeight());
			if (viewWidth <= 1.0)
				viewWidth = 1920.0;
			if (viewHeight <= 1.0)
				viewHeight = 1080.0;

			boxLeft = Math.Clamp(boxLeft, 0.0, viewWidth);
			boxRight = Math.Clamp(boxRight, 0.0, viewWidth);
			boxTop = Math.Clamp(boxTop, 0.0, viewHeight);
			boxBottom = Math.Clamp(boxBottom, 0.0, viewHeight);

			if (boxRight < boxLeft)
			{
				float swapX = boxLeft;
				boxLeft = boxRight;
				boxRight = swapX;
			}

			if (boxBottom < boxTop)
			{
				float swapY = boxTop;
				boxTop = boxBottom;
				boxBottom = swapY;
			}

			float boxCenterX = (boxLeft + boxRight) * 0.5;
			float boxCenterY = (boxTop + boxBottom) * 0.5;
			if (boxRight - boxLeft < MIN_BOX_SIZE_PX)
			{
				boxLeft = boxCenterX - MIN_BOX_SIZE_PX * 0.5;
				boxRight = boxCenterX + MIN_BOX_SIZE_PX * 0.5;
			}

			if (boxBottom - boxTop < MIN_BOX_SIZE_PX)
			{
				boxTop = boxCenterY - MIN_BOX_SIZE_PX * 0.5;
				boxBottom = boxCenterY + MIN_BOX_SIZE_PX * 0.5;
			}

			// FrameSlot.SetPos places a widget by its top-left corner, so the right and bottom
			// gates have to be offset inwards by their own size or they hang outside the box.
			float cornerSize = Math.Clamp(Math.Min(boxRight - boxLeft, boxBottom - boxTop) * CORNER_SIZE_RATIO, MIN_CORNER_SIZE_PX, MAX_CORNER_SIZE_PX);

			FrameSlot.SetSize(gateTL, cornerSize, cornerSize);
			FrameSlot.SetSize(gateTR, cornerSize, cornerSize);
			FrameSlot.SetSize(gateBL, cornerSize, cornerSize);
			FrameSlot.SetSize(gateBR, cornerSize, cornerSize);

			ImageWidget imageTL = ImageWidget.Cast(gateTL);
			ImageWidget imageTR = ImageWidget.Cast(gateTR);
			ImageWidget imageBL = ImageWidget.Cast(gateBL);
			ImageWidget imageBR = ImageWidget.Cast(gateBR);
			if (imageTL)
				imageTL.SetSize(cornerSize, cornerSize);
			if (imageTR)
				imageTR.SetSize(cornerSize, cornerSize);
			if (imageBL)
				imageBL.SetSize(cornerSize, cornerSize);
			if (imageBR)
				imageBR.SetSize(cornerSize, cornerSize);

			FrameSlot.SetPos(gateTL, boxLeft, boxTop);
			FrameSlot.SetPos(gateTR, boxRight - cornerSize, boxTop);
			FrameSlot.SetPos(gateBL, boxLeft, boxBottom - cornerSize);
			FrameSlot.SetPos(gateBR, boxRight - cornerSize, boxBottom - cornerSize);
		}

		if (m_eLockingData.lockingProgress >= 100.0)
		{
			m_wDisplay.SetColorInt(COLOR_GREEN);
			vector uiPos = displayWorkspace.ProjWorldToScreen(m_eLockingData.lockingPos, launcherWorld);
			if (uiPos[2] > 0.0)
			{
				lockCross.SetWidthOverride(46);
				lockCross.SetHeightOverride(46);
				FrameSlot.SetSize(lockCross, 46, 46);
				lockCross.SetColorInt(Color.GRAY);
				FrameSlot.SetPos(lockCross, uiPos[0] - 23.0, uiPos[1] - 23.0);
				lockCross.SetVisible(true);
			}
			else
			{
				lockCross.SetVisible(false);
			}
		}
		else
		{
			m_wDisplay.SetColorInt(Color.GRAY);
			lockCross.SetVisible(false);
		}
	}

	//------------------------------------------------------------------------------------------------
	protected bool WorldToScreenBounds(
		out vector boundsMin,
		out vector boundsMax,
		WorkspaceWidget displayWorkspace,
		BaseWorld launcherWorld,
		vector margins)
	{
		boundsMin = vector.Zero;
		boundsMax = vector.Zero;

		if (!lockingTarget || !displayWorkspace || !launcherWorld)
			return false;

		// Hull box in local space. No aim-point offset is added: GetBounds is already the
		// box around the target hull.
		vector objectBoundsMin;
		vector objectBoundsMax;
		lockingTarget.GetBounds(objectBoundsMin, objectBoundsMax);

		float marginsX = margins[0];
		float marginsY = margins[1];
		float marginsZ = margins[2];

		float boundsMinX = Math.Min(objectBoundsMin[0] - marginsX, 0.0);
		float boundsMinY = Math.Min(objectBoundsMin[1] - marginsY, 0.0);
		float boundsMinZ = Math.Min(objectBoundsMin[2] - marginsZ, 0.0);

		float boundsMaxX = Math.Max(objectBoundsMax[0] + marginsX, 0.0);
		float boundsMaxY = Math.Max(objectBoundsMax[1] + marginsY, 0.0);
		float boundsMaxZ = Math.Max(objectBoundsMax[2] + marginsZ, 0.0);

		vector boundsCorners[8] = {
			Vector(boundsMinX, boundsMinY, boundsMinZ),
			Vector(boundsMinX, boundsMinY, boundsMaxZ),
			Vector(boundsMinX, boundsMaxY, boundsMinZ),
			Vector(boundsMinX, boundsMaxY, boundsMaxZ),
			Vector(boundsMaxX, boundsMinY, boundsMinZ),
			Vector(boundsMaxX, boundsMinY, boundsMaxZ),
			Vector(boundsMaxX, boundsMaxY, boundsMinZ),
			Vector(boundsMaxX, boundsMaxY, boundsMaxZ)
		};

		bool anyVisible = false;
		float minX = 0.0;
		float minY = 0.0;
		float maxX = 0.0;
		float maxY = 0.0;

		foreach (vector corner : boundsCorners)
		{
			vector screenPos = displayWorkspace.ProjWorldToScreen(lockingTarget.CoordToParent(corner), launcherWorld);
			if (screenPos[2] > 0.0)
			{
				float screenPosX = screenPos[0];
				float screenPosY = screenPos[1];

				if (!anyVisible)
				{
					minX = screenPosX;
					maxX = screenPosX;
					minY = screenPosY;
					maxY = screenPosY;
					anyVisible = true;
				}
				else
				{
					if (screenPosX < minX)
						minX = screenPosX;
					if (screenPosX > maxX)
						maxX = screenPosX;
					if (screenPosY < minY)
						minY = screenPosY;
					if (screenPosY > maxY)
						maxY = screenPosY;
				}
			}
		}

		if (!anyVisible)
			return false;

		boundsMin[0] = minX;
		boundsMin[1] = minY;
		boundsMax[0] = maxX;
		boundsMax[1] = maxY;
		return true;
	}

	//------------------------------------------------------------------------------------------------
	private void Debug_DrawLineSimple(vector start, vector end, array<ref Shape> dbgShapes, int color = 0xFFFFFFFF)
	{
		if (!dbgShapes)
			return;

		vector p[2];
		p[0] = start;
		p[1] = end;

		int shapeFlags = ShapeFlags.NOOUTLINE;
		Shape s = Shape.CreateLines(color, shapeFlags, p, 2);
		dbgShapes.Insert(s);
	}
};
