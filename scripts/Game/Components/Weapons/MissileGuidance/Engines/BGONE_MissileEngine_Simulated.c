[BaseContainerProps()]
class BGONE_MissileEngine_Simulated : BGONE_MissileEngine_Base
{
	[Attribute("0.01", UIWidgets.Slider, "Max deflection of the missile fins, expressed as radians of turn per 10 ms tick (0.01 = 1 rad/s).", "0 0.1 0.0005", precision: 4, category: "BGONE")]
	protected float m_fMaxDeflection;

	//------------------------------------------------------------------------------------------------
	//! Fin deflection is authored per 10 ms control tick, so convert it to radians/second to keep the
	//! turn rate framerate independent.
	protected float GetMaxTurnRateRad()
	{
		return Math.Max(m_fMaxDeflection, 0.0) / 0.01;
	}

	//------------------------------------------------------------------------------------------------
	//! Rotates inCurrentDir toward inDesiredDir by at most inMaxAngleRad, in direction space.
	protected vector TurnTowardsDirection(vector inCurrentDir, vector inDesiredDir, float inMaxAngleRad)
	{
		float dot = Math.Clamp(vector.Dot(inCurrentDir, inDesiredDir), -1.0, 1.0);
		float angle = Math.Acos(dot);
		if (angle <= 0.0001)
			return inDesiredDir;

		float turnAngle = Math.Min(angle, Math.Max(inMaxAngleRad, 0.0));
		if (turnAngle <= 0.0001)
			return inCurrentDir;

		float sinAngle = Math.Sin(angle);
		if (sinAngle < 0.0001)
		{
			// Exactly opposite directions share no turn plane; pick a perpendicular one so the missile
			// keeps turning instead of stalling on an unresolvable cross product.
			vector perp = inCurrentDir.Perpend();
			if (perp.LengthSq() < 0.000001)
				return inDesiredDir;

			return inCurrentDir * Math.Cos(turnAngle) + perp.Normalized() * Math.Sin(turnAngle);
		}

		// Unit tangent of the great circle running from currentDir toward desiredDir.
		vector tangent = (inDesiredDir - inCurrentDir * dot) / sinAngle;
		vector turned = inCurrentDir * Math.Cos(turnAngle) + tangent * Math.Sin(turnAngle);
		if (turned.LengthSq() < 0.000001)
			return inDesiredDir;

		return turned.Normalized();
	}

	//------------------------------------------------------------------------------------------------
	override bool ProcessFrame(Projectile projectile, vector targetPos, float flightTime, float timeSlice)
	{
		if (m_fTimeToLive > 0 && flightTime >= m_fTimeToLive)
			return true;

		if (!projectile || timeSlice <= 0.0001)
			return false;

		MissileMoveComponent moveComp = ResolveMoveComponent(projectile);
		vector currentVel;
		if (!ReadVelocity(projectile, moveComp, currentVel))
			return false;

		float currentSpeedSq = currentVel.LengthSq();
		if (currentSpeedSq < 0.000001)
			return false;

		float currentSpeed = Math.Sqrt(currentSpeedSq);
		vector currentDir = currentVel / currentSpeed;
		vector newDir = currentDir;

		if (targetPos != vector.Zero)
		{
			vector toTarget = vector.Direction(projectile.GetOrigin(), targetPos);
			if (toTarget.LengthSq() > 0.000001)
				newDir = TurnTowardsDirection(currentDir, toTarget.Normalized(), GetMaxTurnRateRad() * timeSlice);
		}

		// Respect the engine's thrust delay / burn / coast curve instead of holding the raw velocity.
		float desiredSpeed = ComputePhaseSpeed(flightTime, currentSpeed);
		vector angularVel = ComputeAngularVelocity(projectile, newDir, timeSlice);
		ApplyMotion(projectile, moveComp, newDir * desiredSpeed, angularVel);

		return false;
	}
};
