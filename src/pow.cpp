// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2016 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "pow.h"

#include "arith_uint256.h"
#include "chain.h"
#include "chainparams.h"
#include "primitives/block.h"
#include "timedata.h"
#include "uint256.h"
#include "util.h"
#include "validation.h"

unsigned int static DarkGravityWave(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params& params) {
    /* current difficulty formula, dash - DarkGravity v3, written by Evan Duffield - evan@dashpay.io */
    const CBlockIndex *pBlockLastSolved = pindexLast;
    const CBlockIndex *pBlockReading = pindexLast;
    int64_t nActualTimespan = 0;
    int64_t nLastBlockTime  = 0;
    const int64_t nPastBlocksMin = 10;
    const int64_t nPastBlocksMax = 12;
    int64_t nCountBlocks = 0;
    arith_uint256 bnPastDifficultyAverage;
    arith_uint256 bnPastDifficultyAveragePrev;
    
    const auto bnPowLimit = UintToArith256 (params.powLimit);

    if (pindexLast->nHeight > 57646 && pindexLast->nHeight < 57651)
        return bnPowLimit.GetCompact();

    if (pBlockLastSolved == nullptr || pBlockLastSolved->nHeight < nPastBlocksMin || params.fPowNoRetargeting)
        return bnPowLimit.GetCompact();

    // Emergency Difficulty Reset (EDR).
    //
    // Normal DGW3 only retargets when a block gets found, and moves the
    // target at most 3x per block. That's fine for ordinary hashrate
    // swings, but if a big pool floods hash for a run of blocks then
    // drops off, the target can end up way too high with no way back
    // down until someone actually finds a block at that difficulty.
    // Depending how big the spike was, that could take hours, days,
    // or basically never with what's left of the hashrate.
    //
    // This eases the target based on the candidate block's own
    // timestamp, not a live clock read, because GetNextWorkRequired
    // runs both when a miner builds a template and when a node
    // validates someone else's block (see validation.cpp). If this
    // used GetAdjustedTime() directly, a validator's "now" wouldn't
    // match the miner's "now" from build time and otherwise-valid
    // blocks would get rejected. pblock->nTime is fixed in the header
    // so every node checking a given block sees the same value.
    //
    // The threshold here sits well above EDR_MAX_FUTURE_BLOCK_TIME
    // (chain.h). Nodes already reject any block that claims to be
    // further in the future than that bound, so a miner can't fake
    // enough elapsed time to trigger this early for free.
    //
    // Also gated behind nEDRActivationHeight (same idea as
    // nYesPowerFork below), so nothing here changes before that
    // height and nobody gets forked off the chain just for not
    // having upgraded yet.
    if (pindexLast->nHeight + 1 >= nEDRActivationHeight) {
        const int64_t nEDRThreshold = params.nPowTargetSpacing * 6; // 30 min on a 5-min chain
        const int64_t nTimeSinceLast = pblock->GetBlockTime() - pindexLast->GetBlockTime();
        if (nTimeSinceLast > nEDRThreshold) {
            arith_uint256 bnEased;
            bnEased.SetCompact(pindexLast->nBits);
            const int64_t nPeriods = nTimeSinceLast / nEDRThreshold;
            for (int64_t i = 0; i < nPeriods && bnEased < bnPowLimit; i++)
                bnEased *= 2;
            if (bnEased > bnPowLimit)
                bnEased = bnPowLimit;
            return bnEased.GetCompact();
        }
    }

    for (unsigned int i = 1; pBlockReading && pBlockReading->nHeight > 0; i++)
    {
        if (nPastBlocksMax > 0 && i > nPastBlocksMax) { break; }
        nCountBlocks++;

        if (nCountBlocks <= nPastBlocksMin) {
            if (nCountBlocks == 1) {
                bnPastDifficultyAverage.SetCompact (pBlockReading->nBits); 
            } else { 
                bnPastDifficultyAverage = ((bnPastDifficultyAveragePrev * nCountBlocks) + (arith_uint256().SetCompact(pBlockReading->nBits))) / (nCountBlocks + 1); 
            }
            bnPastDifficultyAveragePrev = bnPastDifficultyAverage;
        }

        if (nLastBlockTime > 0) {
            int64_t Diff = (nLastBlockTime - pBlockReading->GetBlockTime());
            nActualTimespan += Diff;
        }

        nLastBlockTime = pBlockReading->GetBlockTime();

        if (pBlockReading->pprev == nullptr) { 
            assert(pBlockReading); 
            break; 
        }

        pBlockReading = pBlockReading->pprev;
    }

    arith_uint256 bnNew(bnPastDifficultyAverage);

    int64_t _nTargetTimespan = nCountBlocks * params.nPowTargetSpacing;

    if (nActualTimespan < _nTargetTimespan / 3)
        nActualTimespan = _nTargetTimespan / 3;
    if (nActualTimespan > _nTargetTimespan * 3)
        nActualTimespan = _nTargetTimespan * 3;

    // Retarget
    bnNew *= nActualTimespan;
    bnNew /= _nTargetTimespan;

    if (bnNew > bnPowLimit) {
        bnNew = bnPowLimit;
    }

    return bnNew.GetCompact();
}

unsigned int GetNextWorkRequired(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params& params)
{
    assert(pindexLast != nullptr);

    // as argon2d/yespower are entirely different algorithms, we place
    //        a period of 10 blocks between them which is minimum difficulty
    if ((pindexLast->nHeight+1 >= nYesPowerFork-5) &&
        (pindexLast->nHeight+1 <= nYesPowerFork+5))
        return UintToArith256(params.powLimit).GetCompact();

    return DarkGravityWave (pindexLast, pblock, params);
}

unsigned int CalculateNextWorkRequired(const CBlockIndex* pindexLast, int64_t nFirstBlockTime, const Consensus::Params& params)
{
    if (params.fPowNoRetargeting)
        return pindexLast->nBits;

    // Limit adjustment step
    int64_t nActualTimespan = pindexLast->GetBlockTime() - nFirstBlockTime;
    if (nActualTimespan < params.nPowTargetTimespan/4)
        nActualTimespan = params.nPowTargetTimespan/4;
    if (nActualTimespan > params.nPowTargetTimespan*4)
        nActualTimespan = params.nPowTargetTimespan*4;

    // Retarget
    const arith_uint256 bnPowLimit = UintToArith256(params.powLimit);
    arith_uint256 bnNew;
    bnNew.SetCompact(pindexLast->nBits);
    bnNew *= nActualTimespan;
    bnNew /= params.nPowTargetTimespan;

    if (bnNew > bnPowLimit)
        bnNew = bnPowLimit;

    return bnNew.GetCompact();
}

bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    bool fNegative;
    bool fOverflow;
    arith_uint256 bnTarget;

    bnTarget.SetCompact(nBits, &fNegative, &fOverflow);

    // Check range
    if (fNegative || bnTarget == 0 || fOverflow || bnTarget > UintToArith256(params.powLimit))
        return false;

    // Check proof of work matches claimed amount
    if (UintToArith256(hash) > bnTarget)
        return false;

    return true;
}
