
#ifndef __STRPOOL_H__
#define __STRPOOL_H__

/*
===============================================================================

	idStrPool

===============================================================================
*/

class idStrPool;

class idPoolStr : public idStr {
	friend class idStrPool;

public:
						idPoolStr() { numUsers = 0; }
						~idPoolStr() { assert( numUsers == 0 ); }

						// returns total size of allocated memory
	size_t				Allocated( void ) const { return idStr::Allocated(); }
						// returns total size of allocated memory including size of string pool type
	size_t				Size( void ) const { return sizeof( *this ) + Allocated(); }
						// returns a pointer to the pool this string was allocated from
	const idStrPool *	GetPool( void ) const { return pool; }

private:
	idStrPool *			pool;
	mutable int			numUsers;
};

class idStrPool {
public:
						idStrPool() { caseSensitive = true; }

	void				SetCaseSensitive( bool caseSensitive );

	int					Num( void ) const { return pool.Num(); }
	size_t				Allocated( void ) const;
	size_t				Size( void ) const;

	const idPoolStr *	operator[]( int index ) const { return pool[index]; }

	const idPoolStr *	AllocString( const char *string );
	void				FreeString( const idPoolStr *poolStr );
	const idPoolStr *	CopyString( const idPoolStr *poolStr );
	void				Clear( void );

// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
#if defined(_RV_MEM_SYS_SUPPORT)
	void				SetAllocatorHeap ( rvHeap* heap )
	{
		assert(heap);
		pool.SetAllocatorHeap(heap);
		poolHash.SetAllocatorHeap(heap);
	}
#endif
// RAVEN END

private:
	void				Rehash( int newHashSize );

	bool				caseSensitive;
	idList<idPoolStr *>	pool;
	idHashIndex			poolHash;
};

/*
================
idStrPool::Rehash
================
*/
ID_INLINE void idStrPool::Rehash( int newHashSize ) {
	const int count = pool.Num();
	poolHash.Clear( newHashSize, count > 0 ? count : newHashSize );
	for ( int i = 0; i < count; i++ ) {
		const int h = poolHash.GenerateKey( pool[i]->c_str(), caseSensitive );
		poolHash.Add( h, i );
	}
}

/*
================
idStrPool::SetCaseSensitive
================
*/
ID_INLINE void idStrPool::SetCaseSensitive( bool caseSensitive ) {
	if ( this->caseSensitive == caseSensitive ) {
		return;
	}
	this->caseSensitive = caseSensitive;
	if ( pool.Num() > 0 ) {
		Rehash( poolHash.GetHashSize() );
	}
}

/*
================
idStrPool::AllocString
================
*/
ID_INLINE const idPoolStr *idStrPool::AllocString( const char *string ) {
	int i, hash;
	idPoolStr *poolStr;

	if ( string == NULL ) {
		string = "";
	}

	hash = poolHash.GenerateKey( string, caseSensitive );
	if ( caseSensitive ) {
		for ( i = poolHash.First( hash ); i != -1; i = poolHash.Next( i ) ) {
			if ( pool[i]->Cmp( string ) == 0 ) {
				pool[i]->numUsers++;
				return pool[i];
			}
		}
	} else {
		for ( i = poolHash.First( hash ); i != -1; i = poolHash.Next( i ) ) {
			if ( pool[i]->Icmp( string ) == 0 ) {
				pool[i]->numUsers++;
				return pool[i];
			}
		}
	}

// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
#if defined(_RV_MEM_SYS_SUPPORT)
	RV_PUSH_SYS_HEAP_ID(RV_HEAP_ID_PERMANENT);
#endif
// RAVEN END
	poolStr = new idPoolStr;
// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
#if defined(_RV_MEM_SYS_SUPPORT)
	RV_POP_HEAP();
#endif
// RAVEN END
	*static_cast<idStr *>(poolStr) = string;
	poolStr->pool = this;
	poolStr->numUsers = 1;
	const int index = pool.Append( poolStr );
	// openQ4: grow hash buckets as the string pool expands so large level
	// dictionaries keep O(1) lookup chains instead of piling into 1,024 slots.
	const int currentHashSize = poolHash.GetHashSize();
	if ( pool.Num() > currentHashSize && currentHashSize < ( 1 << 20 ) ) {
		Rehash( currentHashSize * 2 );
	} else {
		poolHash.Add( hash, index );
	}
	return poolStr;
}

/*
================
idStrPool::FreeString
================
*/
ID_INLINE void idStrPool::FreeString( const idPoolStr *poolStr ) {
	int i, hash;

	if ( poolStr == NULL ) {
		return;
	}
	assert( poolStr->numUsers >= 1 );
	assert( poolStr->pool == this );

	poolStr->numUsers--;
	if ( poolStr->numUsers <= 0 ) {
		hash = poolHash.GenerateKey( poolStr->c_str(), caseSensitive );
		for ( i = poolHash.First( hash ); i != -1; i = poolHash.Next( i ) ) {
			if ( pool[i] == poolStr ) {
				break;
			}
		}
		if ( i == -1 ) {
			poolStr->numUsers = 0;
			return;
		}
		assert( pool[i] == poolStr );
		delete pool[i];
		// openQ4: fill the hole with the last string. Removing the index used
		// to close the gap in the list and then renumber the whole hash index,
		// a walk over every string in the pool for each one freed - and the
		// two pools are every dictionary key and value in the process, so
		// clearing a level's dictionaries was quadratic in their number.
		// Nothing keeps a string's position: the hash index is the only user.
		const int last = pool.Num() - 1;
		poolHash.Remove( hash, i );
		if ( i != last ) {
			const int lastHash = poolHash.GenerateKey( pool[last]->c_str(), caseSensitive );
			poolHash.Remove( lastHash, last );
			pool[i] = pool[last];
			poolHash.Add( lastHash, i );
		}
		pool.SetNum( last, false );
	}
}

/*
================
idStrPool::CopyString
================
*/
ID_INLINE const idPoolStr *idStrPool::CopyString( const idPoolStr *poolStr ) {
	if ( poolStr == NULL ) {
		return AllocString( "" );
	}

	assert( poolStr->numUsers >= 1 );

	if ( poolStr->pool == this ) {
		// the string is from this pool so just increase the user count
		poolStr->numUsers++;
		return poolStr;
	} else {
		// the string is from another pool so it needs to be re-allocated from this pool.
		return AllocString( poolStr->c_str() );
	}
}

/*
================
idStrPool::Clear
================
*/
ID_INLINE void idStrPool::Clear( void ) {
	int i;

	for ( i = 0; i < pool.Num(); i++ ) {
		pool[i]->numUsers = 0;
	}
	pool.DeleteContents( true );
	poolHash.Free();
}

/*
================
idStrPool::Allocated
================
*/
ID_INLINE size_t idStrPool::Allocated( void ) const {
	int i;
	size_t size;

	size = pool.Allocated() + poolHash.Allocated();
	for ( i = 0; i < pool.Num(); i++ ) {
		size += pool[i]->Allocated();
	}
	return size;
}

/*
================
idStrPool::Size
================
*/
ID_INLINE size_t idStrPool::Size( void ) const {
	int i;
	size_t size;

	size = pool.Size() + poolHash.Size();
	for ( i = 0; i < pool.Num(); i++ ) {
		size += pool[i]->Size();
	}
	return size;
}

#endif /* !__STRPOOL_H__ */
