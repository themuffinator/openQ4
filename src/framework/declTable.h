// Copyright (C) 2004 Id Software, Inc.
//

#ifndef __DECLTABLE_H__
#define __DECLTABLE_H__

/*
===============================================================================

	tables are used to map a floating point input value to a floating point
	output value, with optional wrap / clamp and interpolation

===============================================================================
*/

// RAVEN BEGIN
// jsinger: allow support for serialization/deserialization of binary decls
#ifdef RV_BINARYDECLS
class idDeclTable : public idDecl, public Serializable<'DTAB'> {
public:
// jsinger: allow exporting of this decl type in a preparsed form
	virtual void			Write( SerialOutputStream &stream) const;
	virtual void			AddReferences() const;
							idDeclTable( SerialInputStream &stream);
#else
class idDeclTable : public idDecl {
#endif
public:
							idDeclTable();
	virtual size_t			Size( void ) const;
	virtual const char *	DefaultDefinition( void ) const;
	virtual bool			Parse( const char *text, const int textLength ) override;
	virtual bool			Parse( const char *text, const int textLength, bool noCaching ) override;
	virtual void			FreeData( void );

// RAVEN BEGIN
// jscott: for BSE
			float			GetMaxValue( void ) const { return( maxValue ); }
			float			GetMinValue( void ) const { return( minValue ); }
// bdube: made virtual so it can be accessed in game
	virtual float			TableLookup( float index ) const;
// openQ4: TableLookup itself, for callers that evaluate many values a frame
// (BSE envelopes) and cannot afford a virtual call for each
			float			TableLookupInline( float index ) const;
// jscott: to prevent a recursive crash
	virtual	bool			RebuildTextSource( void ) { return( false ); }
// scork: for detailed error-reporting
	virtual	bool			Validate( const char *psText, int iTextLength, idStr &strReportTo ) const;
// RAVEN END

private:
	bool					clamp;
	bool					snap;
// RAVEN BEGIN
// jscott: for BSE
	float					minValue;
	float					maxValue;
// RAVEN END
	idList<float>			values;
};

/*
=================
idDeclTable::TableLookupInline
=================
*/
ID_INLINE float idDeclTable::TableLookupInline( float index ) const {
	int iIndex;
	float iFrac;

	int domain = values.Num() - 1;

	// A single-value table (Parse appends a wrap copy, so two entries) evaluates
	// to 1, as in Quake 4. That includes the "{ { 0 } }" default for a missing
	// table, so an envelope or material naming one runs at full strength.
	if ( domain <= 1 ) {
		return 1.0f;
	}

	if ( clamp ) {
		index *= (domain-1);
		if ( index >= domain - 1 ) {
			return values[domain - 1];
		} else if ( !( index > 0 ) ) {
			// openQ4: written so that a NaN index lands here too. It failed
			// both tests as they were, and the integer it converts to indexed
			// the table two billion entries before its start.
			return values[0];
		}
		iIndex = idMath::Ftoi( index );
		iFrac = index - iIndex;
	} else {
		index *= domain;

		if ( index < 0 ) {
			index += domain * idMath::Ceil( -index / domain );
		}

		iIndex = idMath::FtoiFast( idMath::Floor( index ) );
		iFrac = index - iIndex;
		iIndex = iIndex % domain;
		if ( iIndex < 0 || iFrac < 0.0f ) {
			iIndex = 0;
			iFrac = 0.0f;
		}
	}

	if ( !snap ) {
		// we duplicated the 0 index at the end at creation time, so we
		// don't need to worry about wrapping the filter
		return values[iIndex] * ( 1.0f - iFrac ) + values[iIndex + 1] * iFrac;
	}

	return values[iIndex];
}

#endif /* !__DECLTABLE_H__ */
