//
// cle/v3d_packet_helpers.h
//
// Freestanding bit-packing helpers for Mesa XML-generated V3D packet headers
// (v3d_packet_v42_pack.h / v3d_packet_v71_pack.h) in Circle bare metal.
//
// Circle - A C++ bare metal environment for Raspberry Pi
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
#ifndef _v3d_cle_v3d_packet_helpers_h
#define _v3d_cle_v3d_packet_helpers_h

#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <circle/util.h>

#ifdef __cplusplus
#ifndef restrict
#define restrict __restrict__
#endif
#endif

typedef void __gen_user_data;

struct TV3DClAddr
{
	uint32_t offset;
};

#define __gen_address_type struct TV3DClAddr

static inline uint32_t __gen_address_offset (const struct TV3DClAddr *pAddr)
{
	return pAddr->offset;
}

static inline void __gen_emit_reloc (__gen_user_data *pData, const struct TV3DClAddr *pAddr)
{
	(void) pData;
	(void) pAddr;
}

static inline uint32_t fui (float f)
{
	uint32_t u = 0;
	memcpy (&u, &f, sizeof u);
	return u;
}

static inline uint64_t util_bitpack_uint (uint64_t v, uint32_t start, uint32_t end)
{
	(void) end;
	return v << start;
}

static inline uint64_t util_bitpack_sint (int64_t v, uint32_t start, uint32_t end)
{
	const uint32_t bits = end - start + 1U;
	const uint64_t mask = (bits >= 64U) ? ~0ULL : ((1ULL << bits) - 1ULL);
	return ((uint64_t) v & mask) << start;
}

static inline uint64_t util_bitpack_ufixed (float v, uint32_t start, uint32_t end,
					    uint32_t fract_bits)
{
	const float factor = (float) (1U << fract_bits);
	const uint64_t uv  = (uint64_t) (v * factor + 0.5f);
	return util_bitpack_uint (uv, start, end);
}

static inline uint64_t util_bitpack_sfixed (float v, uint32_t start, uint32_t end,
					    uint32_t fract_bits)
{
	const float factor = (float) (1U << fract_bits);
	const int64_t sv   = (int64_t) (v * factor + (v >= 0.0f ? 0.5f : -0.5f));
	return util_bitpack_sint (sv, start, end);
}

#endif
