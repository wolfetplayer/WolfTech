#ifndef __NAVCACHE_HASH_H
#define __NAVCACHE_HASH_H

#include <stddef.h>

struct NavCacheHash_t {
	unsigned int lo;
	unsigned int hi;
};

static inline NavCacheHash_t NavCache_HashInit( void ) {
	NavCacheHash_t hash;
	hash.lo = 0x84222325u;
	hash.hi = 0xcbf29ce4u;
	return hash;
}

static inline NavCacheHash_t NavCache_HashUpdate( NavCacheHash_t hash, const void *data, size_t size ) {
	const unsigned char *bytes = (const unsigned char *)data;
	unsigned long long value = ( (unsigned long long)hash.hi << 32 ) | hash.lo;
	for ( size_t i = 0; i < size; i++ ) {
		value ^= bytes[i];
		value *= 1099511628211ULL;
	}
	hash.lo = (unsigned int)value;
	hash.hi = (unsigned int)( value >> 32 );
	return hash;
}

static inline NavCacheHash_t NavCache_HashBytes( const void *data, size_t size ) {
	return NavCache_HashUpdate( NavCache_HashInit(), data, size );
}

#endif
