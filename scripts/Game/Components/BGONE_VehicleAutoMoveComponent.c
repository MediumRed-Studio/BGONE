[ComponentEditorProps(category: "GameScripted/Vehicles/BGONE", description: "Server-authoritative vehicle shuttling component for moving target tests")]
class BGONE_VehicleAutoMoveComponentClass : ScriptGameComponentClass
{
}

class BGONE_VehicleAutoMoveComponent : ScriptGameComponent
{
	// Longitudinal acceleration used to ramp up to and brake down from m_fSpeed. Snapping
	// velocity instantly is what used to roll the BTR-70s over on the range.
	protected static const float MAX_ACCEL_MPS2 = 6.0;
	// Extra room kept before a lane bound so braking always finishes short of the end.
	protected static const float BRAKE_MARGIN_M = 2.0;
	// A stopped target this close to its lane bound counts as arrived and turns around.
	protected static const float ARRIVAL_EPSILON_M = 3.0;
	// Lateral correction is a P controller on the distance from the lane line.
	protected static const float LATERAL_CORRECTION_GAIN = 0.5;
	// Never apply more than this much sideways velocity, so a badly displaced target
	// eases back onto its lane instead of snapping across it.
	protected static const float MAX_LATERAL_CORRECTION_SPEED = 1.0;
	// Fraction of each angular velocity axis kept per fixed step. Yaw is damped hardest
	// (index 1 is the up axis) so wheel scrub cannot spin the hull out.
	protected static const float ROLL_DAMPING = 0.25;
	protected static const float YAW_DAMPING = 0.05;
	protected static const float PITCH_DAMPING = 0.25;
	// Gentle, clamped uprighting and lane-alignment rates. Kept low so an explosion can
	// still visibly rock the hull before it is pushed back onto its wheels.
	protected static const float UPRIGHT_CORRECTION_GAIN = 1.5;
	protected static const float MAX_UPRIGHT_RATE = 0.8;
	protected static const float YAW_ALIGNMENT_GAIN = 1.0;
	protected static const float MAX_YAW_ALIGNMENT_RATE = 0.4;
	// Local up axis dot world up below this means the hull is on its roof or side.
	protected static const float UPRIGHT_UP_DOT = 0.35;

	[Attribute("10", UIWidgets.Slider, "Horizontal travel speed in m/s", "0 100 1", category: "BGONE")]
	protected float m_fSpeed;

	[Attribute("100", UIWidgets.Slider, "Travel distance before reversing in meters", "10 5000 10", category: "BGONE")]
	protected float m_fTravelDistance;

	protected IEntity m_eOwner;
	protected vector m_vInitialDir;
	protected vector m_vLaneOrigin;
	protected bool m_bMovingForward = true;
	protected float m_fDistanceTraveled;
	// Signed longitudinal speed state, always between 0 and m_fSpeed; the lane direction
	// (m_bMovingForward) carries the sign. Starts at 0 so a fresh target pulls away smoothly.
	protected float m_fCurrentSpeed;
	protected RplComponent m_RplComponent;
	protected DamageManagerComponent m_DamageManager;

	//------------------------------------------------------------------------------------------------
	override void OnPostInit(IEntity owner)
	{
		m_eOwner = owner;
		SetEventMask(owner, EntityEvent.INIT | EntityEvent.FIXEDFRAME);
	}

	//------------------------------------------------------------------------------------------------
	override void EOnInit(IEntity owner)
	{
		m_eOwner = owner;
		if (!m_eOwner)
			return;

		m_RplComponent = RplComponent.Cast(m_eOwner.FindComponent(RplComponent));
		m_DamageManager = DamageManagerComponent.Cast(m_eOwner.FindComponent(DamageManagerComponent));
		m_vLaneOrigin = m_eOwner.GetOrigin();
		m_fCurrentSpeed = 0.0;

		vector mat[4];
		m_eOwner.GetWorldTransform(mat);
		m_vInitialDir = mat[2];
		m_vInitialDir[1] = 0.0;
		if (m_vInitialDir.LengthSq() > 0.0001)
			m_vInitialDir.Normalize();
		else
			m_vInitialDir = Vector(0.0, 0.0, 1.0);
	}

	//------------------------------------------------------------------------------------------------
	//! Route this vehicle along an explicit concrete lane.
	//! Lane origin is the "0 m" end of the lane; the vehicle shuttles between
	//! laneOrigin and laneOrigin + travelDir * travelDistance.
	void ConfigureLane(vector laneOrigin, vector travelDir, float speed, float travelDistance)
	{
		m_vLaneOrigin = laneOrigin;
		m_fSpeed = speed;
		m_fTravelDistance = travelDistance;
		m_bMovingForward = true;
		m_fDistanceTraveled = 0.0;
		m_fCurrentSpeed = 0.0;

		m_vInitialDir = travelDir;
		m_vInitialDir[1] = 0.0;
		if (m_vInitialDir.LengthSq() > 0.0001)
			m_vInitialDir.Normalize();
		else
			m_vInitialDir = Vector(0.0, 0.0, 1.0);
	}

	//------------------------------------------------------------------------------------------------
	override void EOnFixedFrame(IEntity owner, float timeSlice)
	{
		if (!m_eOwner || m_fSpeed <= 0.0)
			return;

		if (!Replication.IsServer())
			return;

		if (m_RplComponent && !m_RplComponent.IsMaster())
			return;

		// Burning wrecks must settle where they died instead of coasting down the lane.
		if (m_DamageManager && m_DamageManager.GetState() == EDamageState.DESTROYED)
			return;

		Physics phys = m_eOwner.GetPhysics();
		if (!phys || !phys.IsDynamic())
			return;

		vector mat[4];
		m_eOwner.GetWorldTransform(mat);

		// A hull knocked onto its roof or side by a near miss cannot drive: stop feeding it
		// velocity so it is never dragged along upside down. It is recovered by the range
		// manager, which respawns flipped targets.
		if (mat[1][1] < UPRIGHT_UP_DOT)
		{
			m_fCurrentSpeed = 0.0;
			return;
		}

		// Track the lane by projection instead of integrating speed * timeSlice: a vehicle
		// that is slowed by a bump or a near-miss blast still reverses at the exact lane
		// bounds, so it can never walk itself off the concrete pad.
		vector curOrigin = m_eOwner.GetOrigin();
		vector laneOffset = curOrigin - m_vLaneOrigin;
		laneOffset[1] = 0.0;

		float proj = vector.Dot(laneOffset, m_vInitialDir);
		float laneLength = Math.Max(m_fTravelDistance, 0.0);
		m_fDistanceTraveled = Math.Clamp(proj, 0.0, laneLength);

		// Distance left to the lane bound we are driving toward, and the distance needed to
		// shed the current speed at MAX_ACCEL_MPS2 plus a safety margin.
		float remainingDistance = 1000000.0;
		if (laneLength > 0.0)
		{
			if (m_bMovingForward)
				remainingDistance = laneLength - proj;
			else
				remainingDistance = proj;

			remainingDistance = Math.Max(remainingDistance, 0.0);
		}

		float stoppingDistance = (m_fCurrentSpeed * m_fCurrentSpeed) / (2.0 * MAX_ACCEL_MPS2) + BRAKE_MARGIN_M;

		float targetSpeed = m_fSpeed;
		if (remainingDistance <= stoppingDistance)
			targetSpeed = 0.0;

		// Ramp the speed instead of teleporting velocity between +m_fSpeed and -m_fSpeed.
		float speedStep = MAX_ACCEL_MPS2 * timeSlice;
		if (m_fCurrentSpeed < targetSpeed)
			m_fCurrentSpeed = Math.Min(m_fCurrentSpeed + speedStep, targetSpeed);
		else
			m_fCurrentSpeed = Math.Max(m_fCurrentSpeed - speedStep, targetSpeed);

		// Reverse once the hull has come to rest at a lane bound. A target stopped mid-lane
		// (bump, blast) is not at a bound, so the speed ramp above simply pulls it away again.
		if (m_fCurrentSpeed <= 0.05 && laneLength > 0.0 && remainingDistance <= ARRIVAL_EPSILON_M)
		{
			if (m_bMovingForward)
				m_bMovingForward = false;
			else
				m_bMovingForward = true;
		}

		vector moveDir = m_vInitialDir;
		if (!m_bMovingForward)
			moveDir = -m_vInitialDir;

		// Pull the hull back onto the lane line so wheeled targets do not drift sideways
		// over many back-and-forth cycles.
		vector lanePoint = m_vLaneOrigin + m_vInitialDir * proj;
		vector lateralOffset = curOrigin - lanePoint;
		lateralOffset[1] = 0.0;

		vector lateralVel = lateralOffset * -LATERAL_CORRECTION_GAIN;
		lateralVel[1] = 0.0;
		float lateralSpeed = lateralVel.Length();
		if (lateralSpeed > MAX_LATERAL_CORRECTION_SPEED)
			lateralVel = lateralVel * (MAX_LATERAL_CORRECTION_SPEED / lateralSpeed);

		vector currentVel = phys.GetVelocity();
		phys.SetVelocity(Vector(moveDir[0] * m_fCurrentSpeed + lateralVel[0], currentVel[1], moveDir[2] * m_fCurrentSpeed + lateralVel[2]));

		// Damp roll, yaw and pitch so a bump cannot build into a roll-over, then apply a
		// gentle uprighting / lane-alignment correction. The correction is a velocity clamp,
		// not a forced transform, so physics still reacts to blasts.
		vector angVel = phys.GetAngularVelocity();
		angVel[0] = angVel[0] * ROLL_DAMPING;
		angVel[1] = angVel[1] * YAW_DAMPING;
		angVel[2] = angVel[2] * PITCH_DAMPING;

		// Roll/pitch: rotate about cross(up, worldUp) = (-upZ, 0, upX), which is the
		// horizontal axis that tilts the hull's up vector back toward vertical.
		float uprightX = -mat[1][2];
		float uprightZ = mat[1][0];
		float tiltSin = Math.Sqrt(uprightX * uprightX + uprightZ * uprightZ);
		if (tiltSin > 0.001)
		{
			float tiltAngle = Math.Asin(Math.Clamp(tiltSin, 0.0, 1.0));
			float uprightRate = Math.Clamp(tiltAngle * UPRIGHT_CORRECTION_GAIN, 0.0, MAX_UPRIGHT_RATE) / tiltSin;
			angVel[0] = angVel[0] + uprightX * uprightRate;
			angVel[2] = angVel[2] + uprightZ * uprightRate;
		}

		// Yaw: steer the hull's flat forward axis back onto the lane axis. This intentionally
		// uses the fixed lane direction, not the current travel direction, so reversing at a
		// lane bound never makes the hull turn itself around.
		vector flatForward = mat[2];
		flatForward[1] = 0.0;
		if (flatForward.LengthSq() > 0.0001)
		{
			flatForward.Normalize();
			float forwardDot = Math.Clamp(vector.Dot(flatForward, m_vInitialDir), -1.0, 1.0);
			float forwardCrossY = flatForward[2] * m_vInitialDir[0] - flatForward[0] * m_vInitialDir[2];
			float yawError = Math.Atan2(forwardCrossY, forwardDot);
			float yawRate = Math.Clamp(yawError * YAW_ALIGNMENT_GAIN, -MAX_YAW_ALIGNMENT_RATE, MAX_YAW_ALIGNMENT_RATE);
			angVel[1] = angVel[1] + yawRate;
		}

		phys.SetAngularVelocity(angVel);
	}
}
