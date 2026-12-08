#include "g_local.h"

#define ZIPLINE_REACH_DIST 4.0f
#define ZIPLINE_DEFAULT_SPEED 350.0f

static gentity_t *G_ZiplineFindNode( const char *name ) {
	gentity_t *node;

	node = NULL;
	do {
		node = G_Find( node, FOFS( targetname ), name );
		if ( !node ) {
			return NULL;
		}
	} while ( Q_stricmp( node->classname, "info_zipline" ) && Q_stricmp( node->classname, "path_corner" ) );

	return node;
}

static void use_zipline( gentity_t *ent, gentity_t *other, gentity_t *activator ) {
	gentity_t *next;

	if ( !activator || !activator->client ) {
		return;
	}

	if ( activator->client->ps.pm_type != PM_NORMAL ) {
		return;
	}

	if ( activator->client->ps.ziplineSpeed > 0 || activator->client->ziplineHead ) {
		return;
	}

	if ( !ent->target ) {
		return;
	}

	next = G_ZiplineFindNode( ent->target );
	if ( !next ) {
		return;
	}

	VectorCopy( ent->s.origin, activator->client->ps.origin );

	activator->client->ziplineHead = ent;
	activator->client->ziplineNode = next;

	activator->client->ps.ziplineSpeed = ent->speed > 0 ? ent->speed : ZIPLINE_DEFAULT_SPEED;
	VectorCopy( next->s.origin, activator->client->ps.ziplineEnd );
	activator->client->ps.ziplineStartTime = level.time;

	if ( ent->soundPos1 ) {
		G_AddEvent( activator, EV_GENERAL_SOUND, ent->soundPos1 );
	}
	activator->s.loopSound = ent->soundLoop;
}

void SP_info_zipline( gentity_t *self ) {
	char *sound;

	if ( !self->targetname ) {
		G_Printf( "info_zipline with no targetname at %s\n", vtos( self->s.origin ) );
	}

	if ( G_SpawnString( "sndstart", "0", &sound ) ) {
		self->soundPos1 = G_SoundIndex( sound );
	} else {
		self->soundPos1 = G_SoundIndex( "sound/movers/zipline_start.wav" );
	}

	if ( G_SpawnString( "sndloop", "0", &sound ) ) {
		self->soundLoop = G_SoundIndex( sound );
	} else {
		self->soundLoop = G_SoundIndex( "sound/movers/zipline_loop.wav" );
	}

	if ( G_SpawnString( "sndend", "0", &sound ) ) {
		self->soundPos2 = G_SoundIndex( sound );
	} else {
		self->soundPos2 = G_SoundIndex( "sound/movers/zipline_end.wav" );
	}

	self->r.svFlags = SVF_NOCLIENT;
	self->use = use_zipline;
}

void G_ZiplineThink( gentity_t *ent ) {
	gclient_t *client;
	gentity_t *reached;
	gentity_t *next;
	float dist;
	float speed;

	client = ent->client;
	if ( !client->ziplineHead ) {
		return;
	}

	if ( client->ps.ziplineSpeed > 0 ) {
		return;
	}

	reached = client->ziplineNode;
	dist = Distance( client->ps.origin, reached->s.origin );

	if ( dist <= ZIPLINE_REACH_DIST ) {
		G_UseTargets( reached, ent );

		next = reached->target ? G_ZiplineFindNode( reached->target ) : NULL;

		if ( next ) {
			client->ziplineNode = next;

			speed = next->speed > 0 ? next->speed : client->ziplineHead->speed;
			if ( speed <= 0 ) {
				speed = ZIPLINE_DEFAULT_SPEED;
			}

			VectorCopy( next->s.origin, client->ps.ziplineEnd );
			client->ps.ziplineSpeed = speed;
			client->ps.ziplineStartTime = level.time;
			return;
		}
	}

	if ( client->ziplineHead->soundPos2 ) {
		G_AddEvent( ent, EV_GENERAL_SOUND, client->ziplineHead->soundPos2 );
	}
	ent->s.loopSound = 0;
	client->ziplineHead = NULL;
	client->ziplineNode = NULL;
}
