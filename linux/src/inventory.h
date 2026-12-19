#pragma once

#include <stdint.h>
#include <limits.h>

enum { CONSUMABLES = 76 };
#define X_INVENTORY_REGISTRY 0xABB75A0u
#define X_INVALID_TRANSACTION 0xAB3CD80u

/* Xbox places the inventory before the result and takes item flags by
 * reference. The PS5 calls pass a result buffer first and flags by value. */
typedef void (MS *ItemGrant)(void*, uint32_t*, uint32_t, int64_t, uint32_t, uint8_t*);
typedef uintptr_t (MS *Payment)(void*, uint32_t*, const void*, uint8_t);

static void grant_item(ItemGrant grant, uint32_t invalid, uint32_t* out, void* inventory,
                       uint32_t hash, int64_t amount, uint32_t reason, uint8_t flags)
{
	if (!out) return;
	*out = invalid;
	if (inventory && hash && amount > 0 && amount <= INT32_MAX)
		grant(inventory, out, hash, amount, reason, &flags);
}

static void submit_payment(Payment submit, uint32_t invalid, uint32_t* out, void* inventory,
                           const void* request, uint8_t flags)
{
	if (!out) return;
	*out = invalid;
	if (inventory && request) submit(inventory, out, request, flags);
}

/* The PS5 predicate takes an id directly. The Xbox method at 0x4DD0A0
 * first extracts that id from a polymorphic object the menu doesn't have. */
static int accepts_category(uint32_t id)
{
	return (id >> 24) != 0xc0 || id == 0xc0000001u || id - 0xc0000006u < 3u;
}
