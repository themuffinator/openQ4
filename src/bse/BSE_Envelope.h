// Copyright (C) 2007 Id Software, Inc.
//


#ifndef _BSE_ENVELOPE_H_INC_
#define _BSE_ENVELOPE_H_INC_

extern const char sdPoolAllocator_rvEnvParms[];
class rvEnvParms //: public sdPoolAllocator< rvEnvParms, sdPoolAllocator_rvEnvParms, 128 >
{
public:
	friend	class		rvEnvParms1;
	friend	class		rvEnvParms2;
	friend	class		rvEnvParms3;

						rvEnvParms( void ) : mStatic(0), mFastLookUp(0) {}
						rvEnvParms( const rvEnvParms &copy ) { *this = copy; }
						~rvEnvParms( void ) {}
	
			void		SetDefaultType( void );
		//	void		SetType( const char *type ) { mTable = declHolder.declTableType.LocalFind( type ); }
			void		SetType( const idDeclTable *tabl ) { mTable = tabl; }

			idVec3		&GetOffsetRef( void ) { return( mEnvOffset ); }
			const idVec3 &GetOffsetRef( void ) const { return( mEnvOffset ); }
			idVec3		&GetRateRef( void ) { return( mRate ); }
			const idVec3 &GetRateRef( void ) const { return( mRate ); }
			const idDeclTable *GetType( void ) const { return mTable; }
			void		SetIsCount( bool isCount ) { mIsCount = isCount; }

			bool		GetIsCount( void ) const { return( mIsCount != 0 ); }
			void		CalcRate( float *rate, float duration, int count );

			void		Init( void );
			bool		GetMinMax( float &min, float &max );

			void		Evaluate3( const float time, const float *start, const float *rate, const float *end, float *dest );
			void		Evaluate( class rvEnvParms1Particle &env, float time, float oneOverDuration, float *v );
			void		Evaluate( class rvEnvParms2Particle &env, float time, float oneOverDuration, float *v );
			void		Evaluate( class rvEnvParms3Particle &env, float time, float oneOverDuration, float *v );

			void		operator=	( const rvEnvParms &copy );
			bool		operator==	( const rvEnvParms &comp ) const { return( Compare( comp ) ); }
			bool		operator!=	( const rvEnvParms &comp ) const { return( !Compare( comp ) ); }

			void		Finalize( void );
			void		ClearFast( void ) { mFastLookUp = false; }

public:
			bool		Compare( const rvEnvParms &comp ) const;

	const	idDeclTable	*mTable;
			short		mIsCount;
public:
			byte		mStatic;
			byte		mFastLookUp;
//private:
			idVec3		mEnvOffset;
			idVec3		mRate;
};

class rvEnvParms1
{
public:
	friend	class		rvEnvParms;

						rvEnvParms1( void ) {}
						~rvEnvParms1( void ) {}

			void		Init( const rvEnvParms & copy, float duration );
			void		Evaluate( const float time, float *dest );

			float		*GetStart( void ) { return( &mStart ); }
			float		*GetEnd( void ) { return( &mEnd ); }

			void		Scale( const float constant ) { mStart *= constant; mEnd *= constant; }
			void		Transform( const idVec3 normal ) {}
			void		Rotate( const rvAngles &angles );
private:
	const	idDeclTable	*mTable;
			float		mEnvOffset;

			float		mStart;
			float		mRate;
			float		mEnd;
};

class rvEnvParms2
{
public:
	friend	class		rvEnvParms;

						rvEnvParms2( void ) {}
						~rvEnvParms2( void ) {}

			void		Init( const rvEnvParms & copy, float duration );
			void		Evaluate( const float time, float *dest );

			float		*GetStart( void ) { return( mStart.ToFloatPtr() ); }
			float		*GetEnd( void ) { return( mEnd.ToFloatPtr() ); }

			void		Scale( const float constant ) { mStart *= constant; mEnd *= constant; }
			void		Transform( const idVec3 normal ) {}
			void		Rotate( const rvAngles &angles );
private:
	const	idDeclTable	*mTable;
			idVec2		mEnvOffset;

			bool		mFastLookup;
			idVec2		mStart;
			idVec2		mRate;
			idVec2		mEnd;
};

class rvEnvParms3
{
public:
	friend	class		rvEnvParms;

						rvEnvParms3( void ) {}
						~rvEnvParms3( void ) {}

			void		Init( const rvEnvParms & copy, float duration );
			void		Evaluate( const float time, float *dest );

			float		*GetStart( void ) { return( mStart.ToFloatPtr() ); }
			float		*GetEnd( void ) { return( mEnd.ToFloatPtr() ); }

			void		Scale( const float constant ) { mStart *= constant; mEnd *= constant; }
			void		Transform( const idVec3 normal ) { mStart *= normal.ToMat3(); mEnd *= normal.ToMat3(); }
			void		Rotate( const rvAngles &angles );
private:
	const	idDeclTable	*mTable;
			idVec3		mEnvOffset;

			bool		mFastLookup;
			idVec3		mStart;
			idVec3		mRate;
			idVec3		mEnd;
};

class rvEnvParms1Particle
{
public:
	friend	class		rvEnvParms;
	friend	class		rvParticle;

						rvEnvParms1Particle( void ) {}
						~rvEnvParms1Particle( void ) {}

			void		Init( const rvEnvParms & copy, float duration );
			void		Evaluate( const rvEnvParms & params, const float time, float oneOverDuration, float *dest );

			float		*GetStart( void ) { return( &mStart ); }
			float		*GetEnd( void ) { return( &mEnd ); }

			void		Scale( const float constant ) { mStart *= constant; mEnd *= constant; }
			void		Transform( const idVec3 normal ) {}
			void		Rotate( const rvAngles &angles );
private:
			float		mStart;
			float		mEnd;
};

class rvEnvParms2Particle
{
public:
	friend	class		rvEnvParms;
	friend	class		rvParticle;

						rvEnvParms2Particle( void ) {}
						~rvEnvParms2Particle( void ) {}

			void		Init( const rvEnvParms & copy, float duration );
			void		Evaluate( const rvEnvParms & params, const float time, float oneOverDuration, float *dest );

			float		*GetStart( void ) { return( mStart.ToFloatPtr() ); }
			float		*GetEnd( void ) { return( mEnd.ToFloatPtr() ); }

			void		Scale( const float constant ) { mStart *= constant; mEnd *= constant; }
			void		Transform( const idVec3 normal ) {}
			void		Rotate( const rvAngles &angles );
private:
			idVec2		mStart;
			idVec2		mEnd;
};

class rvEnvParms3Particle
{
public:
	friend	class		rvEnvParms;
	friend	class		rvParticle;
	friend  class		rvDebrisParticle;
	friend  class		rvLineParticle;
	friend  class		rvElectricityParticle;

						rvEnvParms3Particle( void ) {}
						~rvEnvParms3Particle( void ) {}

			void		Init( const rvEnvParms & copy, float duration );
			void		Evaluate( const rvEnvParms & params, const float time, float oneOverDuration, float *dest );

			float		*GetStart( void ) { return( mStart.ToFloatPtr() ); }
			float		*GetEnd( void ) { return( mEnd.ToFloatPtr() ); }

			void		Scale( const float constant ) { mStart *= constant; mEnd *= constant; }
			void		Transform( const idMat3 &m ) { mStart *= m; mEnd *= m; }
			void		Transform( const idVec3 normal ) { idMat3 const m = normal.ToMat3(); mStart *= m; mEnd *= m; }
			void		Rotate( const rvAngles &angles );
private:
			idVec3		mStart;
			idVec3		mEnd;
};

// openQ4: the per-particle evaluators, inline. A drawn particle evaluates four to
// six envelopes, and each was a call here plus a virtual call per table lookup.
// The arithmetic and its order are unchanged.
ID_INLINE void rvEnvParms::Evaluate( class rvEnvParms1Particle &env, float time, float oneOverDuration, float *dest ) {
	if ( !dest ) {
		return;
	}

	if ( mTable ) {
		float rate = mRate.x;
		if ( mIsCount ) {
			rate *= oneOverDuration;
		}
		const float lookup = rate * time + mEnvOffset.x;
		const float value = mTable->TableLookupInline( lookup );
		*dest = ( env.mEnd - env.mStart ) * value + env.mStart;
	}
	else {
		*dest = env.mStart;
	}
}

ID_INLINE void rvEnvParms::Evaluate( class rvEnvParms2Particle &env, float time, float oneOverDuration, float *dest ) {
	if ( !dest ) {
		return;
	}
	if ( mFastLookUp && mTable ) {
		float rate = mRate.x;
		if ( mIsCount ) {
			rate = rate * oneOverDuration;
		}
		const float value = mTable->TableLookupInline( rate * time + mEnvOffset.x );
		dest[0] = env.mStart.x + ( env.mEnd.x - env.mStart.x ) * value;
		dest[1] = value * ( env.mEnd.y - env.mStart.y ) + env.mStart.y;
	}
	else if ( mTable ) {
		float rateX = mRate.x;
		float rateY = mRate.y;
		if ( mIsCount ) {
			rateX = rateX * oneOverDuration;
			rateY = oneOverDuration * rateY;
		}
		const float valueX = mTable->TableLookupInline( rateX * time + mEnvOffset.x );
		dest[0] = ( env.mEnd.x - env.mStart.x ) * valueX + env.mStart.x;
		const float valueY = mTable->TableLookupInline( rateY * time + mEnvOffset.y );
		dest[1] = ( env.mEnd.y - env.mStart.y ) * valueY + env.mStart.y;
	}
	else {
		dest[0] = env.mStart.x;
		dest[1] = env.mStart.y;
	}
}

ID_INLINE void rvEnvParms::Evaluate( class rvEnvParms3Particle &env, float time, float oneOverDuration, float *dest ) {
	if ( !dest ) {
		return;
	}
	if ( mFastLookUp && mTable ) {
		float rate = mRate.x;
		if ( mIsCount ) {
			rate = rate * oneOverDuration;
		}
		const float value = mTable->TableLookupInline( rate * time + mEnvOffset.x );
		dest[0] = env.mStart.x + ( env.mEnd.x - env.mStart.x ) * value;
		dest[1] = ( env.mEnd.y - env.mStart.y ) * value + env.mStart.y;
		dest[2] = value * ( env.mEnd.z - env.mStart.z ) + env.mStart.z;
	}
	else if ( mTable ) {
		float rateX = mRate.x;
		float rateY = mRate.y;
		float rateZ = mRate.z;
		if ( mIsCount ) {
			rateX = rateX * oneOverDuration;
			rateY = rateY * oneOverDuration;
			rateZ = oneOverDuration * rateZ;
		}
		const float valueX = mTable->TableLookupInline( rateX * time + mEnvOffset.x );
		dest[0] = ( env.mEnd.x - env.mStart.x ) * valueX + env.mStart.x;
		const float valueY = mTable->TableLookupInline( rateY * time + mEnvOffset.y );
		dest[1] = ( env.mEnd.y - env.mStart.y ) * valueY + env.mStart.y;
		const float valueZ = mTable->TableLookupInline( rateZ * time + mEnvOffset.z );
		dest[2] = ( env.mEnd.z - env.mStart.z ) * valueZ + env.mStart.z;
	}
	else {
		dest[0] = env.mStart.x;
		dest[1] = env.mStart.y;
		dest[2] = env.mStart.z;
	}
}

ID_INLINE void rvEnvParms1Particle::Evaluate( const rvEnvParms &params, const float time, float oneOverDuration, float *dest ) {
	const_cast<rvEnvParms &>( params ).Evaluate( *this, time, oneOverDuration, dest );
}

ID_INLINE void rvEnvParms2Particle::Evaluate( const rvEnvParms &params, const float time, float oneOverDuration, float *dest ) {
	const_cast<rvEnvParms &>( params ).Evaluate( *this, time, oneOverDuration, dest );
}

ID_INLINE void rvEnvParms3Particle::Evaluate( const rvEnvParms &params, const float time, float oneOverDuration, float *dest ) {
	const_cast<rvEnvParms &>( params ).Evaluate( *this, time, oneOverDuration, dest );
}

#endif // _BSE_ENVELOPE_H_INC_
