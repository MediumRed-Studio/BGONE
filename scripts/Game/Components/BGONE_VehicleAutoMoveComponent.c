[ComponentEditorProps(category: "GameScripted/Vehicles/BGONE", description: "Server-authoritative vehicle shuttling component for moving target tests")]
class BGONE_VehicleAutoMoveComponentClass : ScriptGameComponentClass
{
}

class BGONE_VehicleAutoMoveComponent : ScriptGameComponent
{
	// Lateral correction is a P controller on the distance from the lane line.
	protected static const float LATERAL_CORRECTION_GAIN = 1.0;
	// Never apply more than this much sideways velocity, so a badly displaced target
	// eases back onto its lane instead of snapping across it.
	protected static const float MAX_LATERAL_CORRECTION_SPEED = 4.0;
	// Fraction of yaw rate kept each fixed step; suppresses spin-outs while still
	// letting roll/pitch settle on contact.
	protected static const float YAW_DAMPING = 0.05;

	[Attribute("10", UIWidgets.Slider, "Horizontal travel speed in m/s", "0 100 1", category: "BGONE")]
	protected float m_fSpeed;

	[Attribute("100", UIWidgets.Slider, "Travel distance before reversing in meters", "10 5000 10", category: "BGONE")]
	protected float m_fTravelDistance;

	protected IEntity m_eOwner;
	protected vector m_vInitialDir;
	protected vector m_vLaneOrigin;
	protected bool m_bMovingForward = true;
	protected float m_fDistanceTraveled;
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

		// Track the lane by projection instead of integrating speed * timeSlice: a vehicle
		// that is slowed by a bump or a near-miss blast still reverses at the exact lane
		// bounds, so it can never walk itself off the concrete pad.
		vector curOrigin = m_eOwner.GetOrigin();
		vector laneOffset = curOrigin - m_vLaneOrigin;
		laneOffset[1] = 0.0;

		float proj = vector.Dot(laneOffset, m_vInitialDir);
		if (m_fTravelDistance > 0.0)
		{
			if (m_bMovingForward && proj >= m_fTravelDistance)
				m_bMovingForward = false;
			else if (!m_bMovingForward && proj <= 0.0)
				m_bMovingForward = true;
		}

		m_fDistanceTraveled = Math.Clamp(proj, 0.0, m_fTravelDistance);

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
		phys.SetVelocity(Vector(moveDir[0] * m_fSpeed + lateralVel[0], currentVel[1], moveDir[2] * m_fSpeed + lateralVel[2]));

		// Damp yaw only; roll and pitch stay free so the wheels can settle on the concrete.
		vector angVel = phys.GetAngularVelocity();
		angVel[1] = angVel[1] * YAW_DAMPING;
		phys.SetAngularVelocity(angVel);
	}
}
