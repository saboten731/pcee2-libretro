// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+
#pragma once

#include "Vif_HashBucket.h"

// One exact-key VIF dynarec block per VIF instance. Never retain a HashBucket
// chain pointer: HashBucket::add may reallocate the chain, and dVifCompile
// returns the caller's local block. A code-cache reset invalidates this copy.
class VifLastBlock
{
public:
    const nVifBlock* Find(const nVifBlock& key) const
    {
        return m_block.startPtr && m_block.hash_key == key.hash_key &&
            m_block.key0 == key.key0 && m_block.key1 == key.key1 ? &m_block : nullptr;
    }

    void Remember(const nVifBlock& block) { m_block = block; }
    void Reset() { m_block = {}; }

private:
    nVifBlock m_block{};
};
