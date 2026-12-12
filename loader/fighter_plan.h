#pragma once

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

enum class RangeUse { None, Zoning, Setup, Ender, AirMix };

// Stage wall clamp in internal position units, measured in game via the
// F9 WALL PROBE telemetry (opponent |posX| pinned at exactly this value
// across sessions on the training stage). Must match cornerBoundUnits in
// internal/ai/repro_combos.go.
constexpr int32_t kCornerBoundX = 1865000;
constexpr int32_t kCornerNearX = 250000; // gate: within this of a wall
// Defender hurtbox front reaches this far from its center toward the
// attacker (median hurtbox width 122k-129k in the collision PACs; mirrors
// oppHurtboxHalfWidth in internal/ai/repro_combos.go).
constexpr int64_t kOppHurtboxHalfWidth = 60000;

struct FighterMove {
    std::string state;
    std::string motion = "N";
    int startup = 0, lastActive = 0, lastFrame = 0, onBlock = 999;
    int dir = 0, button = 0, reach = 0, damage = 0, reachY = 0, heat = 0;
    int nearReach = 0;
    int fwdMove = 0; // forward lunge during startup (contact separation = press separation - fwdMove)
    int finalHitFrame = 0;
    bool isAir = false;
    bool whiffsCrouching = false;
    bool isLow = false;
    bool isOverhead = false;
    bool isCmdThrow = false;
    bool isInvuln = false;
    bool isAntiAir = false;
    bool isProj = false;
    bool isHKD = false;
    bool isFollowup = false;
    bool preferredPoke = false;
    RangeUse rangeUse = RangeUse::None;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    std::string swordObject;
    std::vector<std::string> hitCancels;
    std::vector<std::string> blockCancels;
    std::vector<std::string> lateCancels; // "late:" tag: CancelEntryStart targets

    // A late gatling target may be pressed after the active window closes,
    // as long as this move has not yet ended.
    bool AllowsLate(const std::string& target, int frame) const {
        return frame <= lastFrame &&
            std::find(lateCancels.begin(), lateCancels.end(), target) != lateCancels.end();
    }

    bool InRange(int64_t x, int y = 0) const {
        return rangeUse == RangeUse::None ? x + kOppHurtboxHalfWidth >= nearReach && x <= reach :
            x >= minX && x <= maxX && y >= minY && y <= maxY;
    }

    int FramesToContact(uint16_t lastInput) const {
        if (motion == "N") return startup + ((lastInput & button) != 0);
        return startup + static_cast<int>(motion.size()) - 1 + (motion == "22" && (lastInput & 15) == 2);
    }
};

struct ComboStep {
    std::string state;
    std::string motion;
    int dir = 5;
    int button = 0;
    int minFrame = 1;
};

struct GeneratedCombo {
    std::string starter;
    int target = 0;
    int heat = 0;
    int damage = 0;
    std::string finisher;
    int hits = 0;
    std::vector<int> stepDamage;  // exact simulated damage per step index (0 for jumps)
    std::vector<ComboStep> steps;
    int carry = 0;  // total opponent displacement toward the corner (internal units)
    int minContact = 0, nominalContact = 0, maxContact = 0; // absent on older plans
    int minWallRoom = 0; // pushback room needed for midscreen follow-ups
    // True when the route's plan needs the starter to land as a counter hit
    // (extra starter stun). Only selectable once the counter latch fired.
    bool counter = false;
    // Proven with the opponent clamped at the stage wall. Only selectable
    // when the opponent is near the wall at confirm.
    bool corner = false;
    // Uses Celica Minerva command normals. Only selectable when Minerva
    // is alive, actionable and near the opponent (puppetReady).
    bool minerva = false;

    bool FitsContact(int64_t dx, int wallGap) const {
        if (wallGap < minWallRoom) return false;
        if (maxContact == 0) return true;
        if (dx < minContact || dx > maxContact) return false;
        // Corner verification started flush with the wall. The room left
        // behind the opponent can be additional pushback before they reach it.
        return !corner || (std::max<int64_t>)(nominalContact, dx) + wallGap <= maxContact;
    }

    // Live contact gate: dx is measured at contact, after the starter
    // lunged an unknown part of its fwdMove, so the modeled activation
    // spacing only lies in [dx, dx+fwdMove]. Accept when that range
    // overlaps the route's activation interval (with the corner clause
    // applied to the feasible activation value, not the upper estimate).
    bool FitsContactRange(int64_t contactDx, int64_t starterFwd, int wallGap) const {
        if (wallGap < minWallRoom) return false;
        if (maxContact == 0) return true;
        const int64_t hi = contactDx + (std::max)(int64_t(0), starterFwd);
        const int64_t hiBound = corner ? int64_t(maxContact) - wallGap : int64_t(maxContact);
        if (corner && int64_t(nominalContact) + wallGap > maxContact) return false;
        return hi >= minContact && contactDx <= hiBound;
    }

    // Opponent HP is sampled after the starter hits. Older plans and puppet
    // starters may lack its per-step damage; use the move table in that case.
    int DamageAfterStarter(int starterDamage, bool flowActive) const {
        const int dealt = !stepDamage.empty() && stepDamage.front() > 0 ? stepDamage.front() : starterDamage;
        const int remaining = (std::max)(0, damage - dealt);
        return flowActive ? remaining * 11 / 10 : remaining;
    }
};

struct FighterPlan {
    std::map<std::string, FighterMove> moves;
    std::vector<GeneratedCombo> combos;

    const FighterMove* Move(const char* state) const {
        auto it = moves.find(state);
        return it == moves.end() ? nullptr : &it->second;
    }

    // Picks the route that pays off most. Routes are kept as a ladder per (starter, target):
    // one free route, plus a 50 Heat route only when it deals strictly more damage. Meter is
    // therefore reserved for routes that actually cash it in. Selection is therefore
    // damage-first (ties go to the cheaper route): taking the highest Heat tier outright
    // could spend 50 Heat on a family variant that deals less damage than the free route.
    const GeneratedCombo* Combo(const std::string& starter, int target, int heat,
                                bool allowCounter = true, bool cornerNear = false) const {
        const GeneratedCombo* best = nullptr;
        for (const auto& c : combos) {
            if (c.starter != starter || c.target != target || c.heat * 100 > heat) continue;
            if (!allowCounter && c.counter) continue;
            if (!cornerNear && c.corner) continue;
            if (!best || c.damage > best->damage ||
                (c.damage == best->damage && (c.heat < best->heat ||
                 (c.heat == best->heat && c.carry > best->carry)))) {
                best = &c;
            }
        }
        return best;
    }

    // Better route that starts from a LATER move of the active route: the AI has already dealt
    // the first stepsDropped steps, so the plan for the current state is the tail of the
    // dedicated route rather than a fresh string. Damage is the residual, i.e. every hit the
    // tail still lands. Returns the route with the highest residual that costs no more Heat.
    const GeneratedCombo* SubRoute(const GeneratedCombo& route, size_t stepsDropped, int heat) const {
        const int spent = route.heat * 100;
        const int budget = heat - spent;
        if (budget < 0) return nullptr;
        int dropped = 0;
        for (size_t i = 0; i < stepsDropped && i < route.stepDamage.size(); ++i) dropped += route.stepDamage[i];
        const GeneratedCombo* best = nullptr;
        int bestResidual = 0;
        for (const auto& c : combos) {
            if (c.counter) continue;
            if (c.starter != route.finisher || c.target != route.target || c.heat * 100 > budget) continue;
            if (c.steps.size() * 2 < route.steps.size()) continue;  // never shorten a long route
            const int residual = c.damage - dropped;
            if (residual > bestResidual) { best = &c; bestResidual = residual; }
        }
        return best;
    }

    // Total damage the active route still deals from the step currently being played, so the AI
    // can tell whether the route will actually finish the opponent.
    static int RemainingDamage(const GeneratedCombo& route, size_t fromStep, int dealtBefore) {
        int left = 0;
        for (size_t i = fromStep; i < route.stepDamage.size(); ++i) left += route.stepDamage[i];
        (void)dealtBefore;
        return left;
    }

    static bool IsPuppetStepState(const std::string& state) {
        return state.compare(0, 10, "NirvanaAtk") == 0 ||
               state.compare(0, 6, "IGAct_") == 0 ||
               state.compare(0, 3, "AN_") == 0;
    }

    static bool RouteUsesPuppet(const GeneratedCombo& c) {
        for (const auto& s : c.steps) {
            if (IsPuppetStepState(s.state)) return true;
        }
        return false;
    }

    static bool RouteUsesOD(const GeneratedCombo& c) {
        for (const auto& s : c.steps) {
            if (s.motion == "OD") return true;
        }
        return false;
    }

    static bool RouteUsesCounter(const GeneratedCombo& c) { return c.counter; }

    static bool RouteUsesCorner(const GeneratedCombo& c) { return c.corner; }

    // On a grounded confirm, salvage one legal hit if the recorded normal
    // cannot reach even at its full hitbox extent, or would come out too late.
    const FighterMove* GroundedConfirmEnder(const GeneratedCombo& route, size_t nextStep,
                                            const FighterMove& from, const FighterMove& planned,
                                            int distance, int stun, bool crouching, int wallGap = kCornerBoundX) const {
        // Exported reach is the generator's 80% proof reach; beyond it the
        // planned normal is not proven to connect, so salvage instead of
        // pressing into space. Reach is judged at contact separation:
        // the planned move lunges fwdMove during its startup, so credit
        // that against the press-time distance (the verifier proves the
        // contact separation, not the press separation). The near edge
        // still gets wall-room credit: at the cancel press, pushback may
        // not have happened yet.
        const int64_t contactDist = (std::max)(int64_t(0), int64_t(distance) - planned.fwdMove);
        if (stun <= 0 || planned.isAir || planned.isFollowup || planned.reach <= 0 ||
            (contactDist + wallGap + kOppHurtboxHalfWidth >= planned.nearReach && contactDist <= planned.reach && planned.startup <= stun)) return nullptr;
        if (std::find(from.hitCancels.begin(), from.hitCancels.end(), planned.state) == from.hitCancels.end()) return nullptr;
        return HitCancelEnder(from, distance, stun, crouching, &route, nextStep);
    }

    const FighterMove* HitCancelEnder(const FighterMove& from, int distance, int stun, bool crouching,
                                      const GeneratedCombo* route = nullptr, size_t nextStep = 0) const {
        const FighterMove* best = nullptr;
        const FighterMove* bestHKD = nullptr;
        for (const auto& name : from.hitCancels) {
            const auto* m = Move(name.c_str());
            if (!m || name.compare(0, 6, "NmlAtk") != 0 || m->motion != "N" || !m->button || m->heat ||
                m->isAir || m->isFollowup || m->isProj || m->isCmdThrow || m->damage <= 0 ||
                m->startup <= 0 || m->startup + 2 > stun || (crouching && m->whiffsCrouching) ||
                !m->InRange((std::max)(int64_t(0), int64_t(distance) - m->fwdMove)) || name == from.state) continue;
            if (route && (name == route->starter || name == route->steps[nextStep].state ||
                std::any_of(route->steps.begin(), route->steps.begin() + nextStep,
                            [&](const ComboStep& s) { return s.state == name; }))) continue;
            if (!best || m->damage > best->damage) best = m;
            if (m->isHKD && (!bestHKD || m->damage > bestHKD->damage)) bestHKD = m;
        }
        // A knockdown finisher is worth a small damage concession for the
        // okizeme it buys (same tolerance as SelectCombo), but a salvage
        // hit must not trade a real conversion for a token knockdown.
        if (best && bestHKD && bestHKD != best) {
            const int tol = (std::max)(120, best->damage / 20);
            if (bestHKD->damage >= best->damage - tol) return bestHKD;
        }
        return best;
    }

    // Smart resource-aware combo selector: avoids wasting 25/50 Heat when a meterless route is
    // already lethal (unless the Heat spend pushes Active Flow to activation), while aggressively
    // cashing in Heat for kills, Active Flow generation (+20p per Heat%), and high-damage conversions.
    // Puppet-segment routes are only eligible when puppetReady (puppet alive, actionable and
    // in position); otherwise the main-character fallback route of the same class is used.
    const GeneratedCombo* SelectCombo(const std::string& starter, int target, int heat, int enemyHP,
                                      bool buildingFlow, bool flowActive, int flowPoints,
                                      bool lowHPFlowBoost, bool puppetReady, bool odReady,
                                      bool counterHit, bool cornerNear = false, int64_t contact = -1, int wallGap = kCornerBoundX) const {
        // `contact` is the live separation at the starter's contact;
        // the activation spacing it came from lies within one starter
        // lunge above it (see FitsContactRange).
        const FighterMove* starterContactMove = Move(starter.c_str());
        const int64_t starterFwd = starterContactMove ? starterContactMove->fwdMove : 0;
        const auto eligible = [&](const GeneratedCombo& c) {
            return (puppetReady || !RouteUsesPuppet(c)) && (odReady || !RouteUsesOD(c)) &&
                   (counterHit || !RouteUsesCounter(c)) && (cornerNear || !RouteUsesCorner(c)) &&
                   (puppetReady || !c.minerva) && (contact < 0 || c.FitsContactRange(contact, starterFwd, wallGap));
        };
        const GeneratedCombo* bestFree = nullptr;
        const GeneratedCombo* bestPaid = nullptr;
        int paidHeat = -1;
        for (const auto& c : combos) {
            if (c.starter != starter || c.target != target || c.heat * 100 > heat) continue;
            if (!eligible(c)) continue;
            if (c.heat > paidHeat) paidHeat = c.heat;
        }
        const auto pickClass = [this, starter, target, heat, &eligible](bool paid, int tierHeat) {
            const GeneratedCombo* best = nullptr;
            const GeneratedCombo* bestHKD = nullptr;
            for (const auto& c : combos) {
                if (c.starter != starter || c.target != target || c.heat * 100 > heat) continue;
                if (!eligible(c)) continue;
                if ((c.heat > 0) != paid || (paid && c.heat != tierHeat)) continue;
                if (!best || c.damage > best->damage ||
                    (c.damage == best->damage && c.carry > best->carry)) best = &c;
                const auto* fin = Move(c.finisher.c_str());
                if (fin && fin->isHKD && (!bestHKD || c.damage > bestHKD->damage)) bestHKD = &c;
            }
            // Within 5% (min 120) of the class maximum, a hard-knockdown
            // finisher wins on better okizeme rather than a few damage points.
            if (best && bestHKD && bestHKD != best) {
                const int tol = (std::max)(120, best->damage / 20);
                if (bestHKD->damage >= best->damage - tol) return bestHKD;
            }
            return best;
        };
        bestFree = pickClass(false, 0);
        bestPaid = pickClass(true, paidHeat);
        if (!bestPaid) return bestFree;
        if (!bestFree) return bestPaid;

        // Cheapest paid tier within the usual 5%/120 tolerance of the top
        // tier's damage wins: same payoff for less Heat.
        {
            const auto* topPaid = bestPaid;
            const int tol = (std::max)(120, topPaid->damage / 20);
            int cheapestHeat = paidHeat;
            for (const auto& c : combos) {
                if (c.starter != starter || c.target != target || c.heat * 100 > heat || c.heat == 0) continue;
                if (eligible(c)) cheapestHeat = (std::min)(cheapestHeat, c.heat);
            }
            for (int tier = cheapestHeat; tier < paidHeat; ++tier) {
                const auto* cand = pickClass(true, tier);
                if (cand && cand->damage >= topPaid->damage - tol) { bestPaid = cand; break; }
            }
        }

        const auto* move = Move(starter.c_str());
        if (enemyHP > 0 && bestFree->DamageAfterStarter(move ? move->damage : 0, flowActive) >= enemyHP + 120) {
            // Free route already kills cleanly: conserve Heat unless spending it triggers Active Flow now.
            if (buildingFlow) {
                const int heatFlow = bestPaid->heat * (lowHPFlowBoost ? 40 : 20);
                const int estHitFlow = bestPaid->hits * (lowHPFlowBoost ? 800 : 400);
                if (flowPoints + heatFlow + estHitFlow >= 10000 &&
                    flowPoints + bestFree->hits * (lowHPFlowBoost ? 800 : 400) < 10000) {
                    return bestPaid;
                }
            }
            return bestFree;
        }
        // Cross-family guard: a free puppet route can out-damage a paid
        // main-character route. Never spend Heat on a strictly worse route
        // unless only the paid one kills.
        if (bestFree->damage >= bestPaid->damage) {
            const int paidRem = bestPaid->DamageAfterStarter(move ? move->damage : 0, flowActive);
            if (enemyHP > 0 && paidRem >= enemyHP + 120) return bestPaid;
            return bestFree;
        }
        // Marginal paid gain: conserve Heat unless the paid route alone
        // kills, triggers Active Flow now, or beats the free route by a
        // real margin (same 5%/120 tolerance as above).
        {
            const int freeRem = bestFree->DamageAfterStarter(move ? move->damage : 0, flowActive);
            const int paidRem = bestPaid->DamageAfterStarter(move ? move->damage : 0, flowActive);
            const bool paidKills = enemyHP > 0 && paidRem >= enemyHP + 120 && freeRem < enemyHP + 120;
            bool flowTrigger = false;
            if (buildingFlow && !paidKills) {
                const int heatFlow = bestPaid->heat * (lowHPFlowBoost ? 40 : 20);
                const int estHitFlow = bestPaid->hits * (lowHPFlowBoost ? 800 : 400);
                flowTrigger = flowPoints + heatFlow + estHitFlow >= 10000 &&
                    flowPoints + bestFree->hits * (lowHPFlowBoost ? 800 : 400) < 10000;
            }
            const int tol = (std::max)(120, bestFree->damage / 20);
            if (!paidKills && !flowTrigger && bestPaid->damage < bestFree->damage + tol) return bestFree;
        }
        return bestPaid;
    }

    const FighterMove* Starter(int distance, int availableFrames, bool crouching, int heat, bool neutral,
                               int retreatPerFrame = 0, int* maxReach = nullptr,
                               bool preferLow = false, uint32_t varietySalt = 0) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        if (maxReach) *maxReach = 0;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || !m.button || m.motion != "N" || m.heat != 0 || m.startup > availableFrames) continue;
            // Opener scoring must not assume a counter hit; CH routes are only
            // reachable through SelectCombo's counter latch.
            const auto* c = Combo(m.state, crouching, heat, false);
            if (crouching && m.whiffsCrouching && !c) continue;
            const bool atTip = m.preferredPoke && distance >= m.reach * 3 / 4;
            if (neutral && (m.onBlock < (atTip ? -12 : -9) || (m.onBlock == 999 && !c))) continue;
            if (m.rangeUse != RangeUse::None && (m.minY > 0 || m.maxY < 0)) continue;
            const int reach = (m.rangeUse == RangeUse::None ? m.reach : m.maxX) - retreatPerFrame * m.startup;
            if (maxReach) *maxReach = (std::max)(*maxReach, reach);
            if (!m.InRange(distance + retreatPerFrame * m.startup)) continue;
            int score = (c ? 450 : (!m.hitCancels.empty() ? 150 : 0)) +
                (std::min)(m.damage, 1800) / 4 - m.startup * (neutral ? 24 : 8);
            if (preferLow && m.isLow) score += 230;
            if (neutral && m.preferredPoke) score += atTip ? 240 : 90;
            if (!neutral && c) score += c->damage; // A guaranteed opening buys the whole conversion.
            if (neutral && varietySalt != 0 && m.onBlock >= -5) {
                const uint32_t h = static_cast<uint32_t>(m.dir * 131 + m.button * 17) ^ (varietySalt * 2654435761u);
                score += static_cast<int>(h % 85u);
            }
            if (score > bestScore) { best = &m; bestScore = score; }
        }
        return best;
    }

    const FighterMove* Overhead(int distance, int maxStartup, int heat, int retreatPerFrame = 0,
                                const char* preferredAct = nullptr) const {
        if (preferredAct && preferredAct[0] != '\0') {
            if (const auto* p = Move(preferredAct)) {
                if (!p->isAir && !p->isFollowup && p->button && p->heat * 100 <= heat && p->startup <= maxStartup &&
                    p->InRange(distance + retreatPerFrame * p->startup)) {
                    return p;
                }
            }
        }
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || !m.isOverhead || !m.button || m.heat * 100 > heat || m.startup > maxStartup) continue;
            if (!m.InRange(distance + retreatPerFrame * m.startup)) continue;
            const int score = (m.onBlock != 999 ? (std::max)(-14, m.onBlock) * 12 : -60) -
                m.startup * 14 + (m.motion == "N" ? 60 : 0) - m.heat * 4;
            if (score > bestScore) { best = &m; bestScore = score; }
        }
        return best;
    }

    const FighterMove* AirAttack(int dx, int relEnemyY, bool vsAir) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (!m.isAir || m.isFollowup || !m.button || m.motion != "N" || m.heat != 0) continue;
            if (m.rangeUse == RangeUse::None ? dx > m.reach + 35000 : !m.InRange(dx, relEnemyY)) continue;
            int score = (std::min)(m.reach, 320000) / 1000 - m.startup * (vsAir ? 26 : 12);
            if (!vsAir && (m.dir == 5 || m.dir == 2)) score += 60;
            if (vsAir && m.button == 16) score += 70;
            if (!vsAir && (m.button == 64 || m.button == 32)) score += 85;
            if (score > bestScore) { best = &m; bestScore = score; }
        }
        return best;
    }

    const FighterMove* CommandThrow(int distance, int maxStartup, int heat) const {
        const FighterMove* best = nullptr;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || !m.isCmdThrow || !m.button || m.heat * 100 > heat || m.startup > maxStartup) continue;
            if (distance > m.reach) continue;
            if (!best || m.startup < best->startup || (m.startup == best->startup && m.damage > best->damage)) {
                best = &m;
            }
        }
        return best;
    }

    const FighterMove* Reversal(int distance, int heat) const {
        const FighterMove* best = nullptr;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || !m.isInvuln || !m.button || m.damage <= 0 || m.heat * 100 > heat) continue;
            if (distance > m.reach) continue;
            // Prefer meterless DP reversals first, then fastest startup.
            if (!best || (m.heat < best->heat) || (m.heat == best->heat && m.startup < best->startup)) {
                best = &m;
            }
        }
        return best;
    }

    const FighterMove* Projectile(int distance, int heat) const {
        const FighterMove* best = nullptr;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || !m.isProj || !m.button || m.heat > 0 || m.heat * 100 > heat || m.startup > 24) continue;
            if (m.onBlock != 999 && m.onBlock < -12) continue;
            if (m.rangeUse != RangeUse::None || !m.InRange(distance)) continue;
            if (!best || m.startup < best->startup) best = &m;
        }
        return best;
    }

    // SkillEstRange is relative to the attacker, including vertical dead zones.
    // Check both the current position and the projected position at startup.
    const FighterMove* RangedMove(RangeUse use, int dx, int relY, int closingSpeed,
                                  bool inAir, int preferredDir = 0) const {
        const FighterMove* best = nullptr;
        const int speed = (std::max)(-18000, (std::min)(18000, closingSpeed));
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.rangeUse != use || m.isAir != inAir || m.isFollowup || !m.button || m.heat || !m.InRange(dx, relY)) continue;
            if (!m.InRange(dx - speed * m.startup, relY)) continue;
            if (best && (m.dir == preferredDir) != (best->dir == preferredDir)) {
                if (m.dir == preferredDir) best = &m;
            } else if (!best || m.startup < best->startup) {
                best = &m;
            }
        }
        return best;
    }

    static bool ParseStep(const std::string& tok, ComboStep& out) {
        const size_t p4 = tok.rfind(':');
        if (p4 == std::string::npos || p4 == 0) return false;
        const size_t p3 = tok.rfind(':', p4 - 1);
        if (p3 == std::string::npos || p3 == 0) return false;
        const size_t p2 = tok.rfind(':', p3 - 1);
        if (p2 == std::string::npos || p2 == 0) return false;
        const size_t p1 = tok.rfind(':', p2 - 1);
        if (p1 == std::string::npos || p1 == 0) return false;

        out.state = tok.substr(0, p1);
        out.motion = tok.substr(p1 + 1, p2 - p1 - 1);
        if (out.state.empty() || out.state.size() > 32 || out.motion.empty() || out.motion.size() > 11) return false;
        try {
            out.dir = std::stoi(tok.substr(p2 + 1, p3 - p2 - 1));
            out.button = std::stoi(tok.substr(p3 + 1, p4 - p3 - 1));
            out.minFrame = std::stoi(tok.substr(p4 + 1));
        } catch (...) {
            return false;
        }
        if (out.dir < 1 || out.dir > 9 || out.minFrame < 0 || out.minFrame > 120) return false;
        if (out.button != 0 && out.button != 16 && out.button != 32 && out.button != 64 && out.button != 128 &&
            !(out.motion == "RC" && out.button == 112) &&
            !(out.motion == "OD" && out.button == 240)) return false;
        return true;
    }

    bool Read(std::istream& file) {
        std::string line;
        while (std::getline(file, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            std::string type;
            std::getline(row, type, '\t');
            if (type == "M") {
                FighterMove m{};
                std::getline(row, m.state, '\t');
                if (!(row >> m.startup >> m.lastActive >> m.lastFrame >> m.onBlock
                          >> m.dir >> m.button >> m.reach >> m.damage >> m.reachY) || m.state.empty() || m.state.size() > 32 || m.startup <= 0 ||
                    m.reach <= 0 || m.dir < 0 || m.dir > 9 || (m.button != 0 && m.button != 16 &&
                    m.button != 32 && m.button != 64 && m.button != 128)) return false;
                std::string link;
                if (!row.eof() && row.get() != '\t') return false;
                while (std::getline(row, link, '\t')) {
                    if (link == "poke") { m.preferredPoke = true; continue; }
                    if (link.compare(0, 6, "sword:") == 0) { m.swordObject = link.substr(6); continue; }
                    const auto colon = link.find(':');
                    const auto tag = link.substr(0, colon);
                    if (tag == "finalhit" && colon != std::string::npos) {
                        std::istringstream value(link.substr(colon + 1));
                        if (!(value >> m.finalHitFrame) || !value.eof() || m.finalHitFrame < m.startup ||
                            (m.lastActive > 0 && m.finalHitFrame > m.lastActive)) return false;
                        continue;
                    }
                    if (tag == "near" && colon != std::string::npos) {
                        std::istringstream value(link.substr(colon + 1));
                        if (!(value >> m.nearReach) || !value.eof() || m.nearReach < 0) return false;
                        continue;
                    }
                    if (tag == "fwd" && colon != std::string::npos) {
                        std::istringstream value(link.substr(colon + 1));
                        if (!(value >> m.fwdMove) || !value.eof()) return false;
                        continue;
                    }
                    if (tag == "zone" || tag == "setup" || tag == "ender" || tag == "air-mix") {
                        if (colon == std::string::npos) return false;
                        std::string values = link.substr(colon + 1);
                        std::replace(values.begin(), values.end(), ':', ' ');
                        std::istringstream range(values);
                        if (!(range >> m.minX >> m.maxX >> m.minY >> m.maxY) || !range.eof() ||
                            m.minX < 0 || m.maxX <= 0 || m.maxX < m.minX || m.maxY < m.minY) return false;
                        if (tag == "zone") m.rangeUse = RangeUse::Zoning;
                        else if (tag == "setup") m.rangeUse = RangeUse::Setup;
                        else if (tag == "ender") m.rangeUse = RangeUse::Ender;
                        else m.rangeUse = RangeUse::AirMix;
                        continue;
                    }
                    if (link == "air") { m.isAir = true; continue; }
                    if (link == "standing-only") { m.whiffsCrouching = true; continue; }
                    if (link == "low") { m.isLow = true; continue; }
                    if (link == "overhead") { m.isOverhead = true; continue; }
                    if (link == "cmdthrow") { m.isCmdThrow = true; continue; }
                    if (link == "invuln") { m.isInvuln = true; continue; }
                    if (link == "antiair") { m.isAntiAir = true; continue; }
                    if (link == "proj") { m.isProj = true; continue; }
                    if (link == "hkd") { m.isHKD = true; continue; }
                    if (link == "followup") { m.isFollowup = true; continue; }
                    if (link.compare(0, 5, "late:") == 0) {
                        std::istringstream names(link.substr(5));
                        std::string name;
                        while (std::getline(names, name, ',')) {
                            if (name.empty() || name.size() > 32) return false;
                            m.lateCancels.push_back(name);
                        }
                        if (m.lateCancels.empty()) return false;
                        continue;
                    }
                    if (link.compare(0, 4, "mot:") == 0) {
                        m.motion = link.substr(4);
                        if (m.motion.empty() || m.motion.size() > 11) return false;
                        continue;
                    }
                    if (link.compare(0, 5, "heat:") == 0) {
                        try {
                            m.heat = std::stoi(link.substr(5));
                        } catch (...) {
                            return false;
                        }
                        if (m.heat < 0 || m.heat > 100) return false;
                        continue;
                    }
                    if (link.compare(0, 2, "B:") == 0) m.blockCancels.push_back(link.substr(2));
                    if (link.compare(0, 2, "B:") == 0 || link.compare(0, 2, "H:") == 0) {
                        link.erase(0, 2);
                        m.hitCancels.push_back(link);
                    }
                }
                if (!moves.emplace(m.state, m).second) return false;
            } else if (type == "C") {
                GeneratedCombo c{};
                std::string targetStr, heatStr, dmgStr, hitsStr, stepDmgStr;
                if (!std::getline(row, c.starter, '\t') ||
                    !std::getline(row, targetStr, '\t') ||
                    !std::getline(row, heatStr, '\t') ||
                    !std::getline(row, dmgStr, '\t') ||
                    !std::getline(row, c.finisher, '\t') ||
                    !std::getline(row, hitsStr, '\t') ||
                    !std::getline(row, stepDmgStr, '\t')) return false;
                try {
                    c.target = std::stoi(targetStr);
                    c.heat = std::stoi(heatStr);
                    c.damage = std::stoi(dmgStr);
                    c.hits = std::stoi(hitsStr);
                } catch (...) {
                    return false;
                }
                if (!Move(c.starter.c_str()) || c.target < 0 || c.target > 2 || c.heat < 0 || c.heat > 100 ||
                    c.damage <= 0 || c.finisher.empty() || c.finisher.size() > 32 || c.hits < 0) {
                    return false;
                }
                if (stepDmgStr != "-") {
                    std::istringstream dmgStream(stepDmgStr);
                    std::string dmgTok;
                    while (std::getline(dmgStream, dmgTok, ',')) {
                        if (dmgTok.empty()) continue;
                        int d = 0;
                        try {
                            d = std::stoi(dmgTok);
                        } catch (...) {
                            return false;
                        }
                        if (d < 0 || d > 60000) return false;
                        c.stepDamage.push_back(d);
                    }
                }
                std::string stepTok;
                while (std::getline(row, stepTok, '\t')) {
                    if (stepTok.empty()) continue;
                    if (stepTok.compare(0, 5, "room:") == 0) {
                        std::istringstream value(stepTok.substr(5));
                        if (!(value >> c.minWallRoom) || !value.eof() || c.minWallRoom < 0) return false;
                        continue;
                    }
                    if (stepTok.compare(0, 8, "contact:") == 0) {
                        std::istringstream range(stepTok.substr(8));
                        char a, b;
                        if (!(range >> c.minContact >> a >> c.nominalContact >> b >> c.maxContact) || !range.eof() ||
                            a != ':' || b != ':' || c.minContact < 0 || c.minContact > c.nominalContact ||
                            c.nominalContact > c.maxContact || c.maxContact <= 0) return false;
                        continue;
                    }
                    if (stepTok.compare(0, 6, "carry:") == 0) {
                        try { c.carry = std::stoi(stepTok.substr(6)); } catch (...) { c.carry = 0; }
                        continue;
                    }
                    if (stepTok == "ch") {
                        c.counter = true;
                        continue;
                    }
                    if (stepTok == "corner") {
                        c.corner = true;
                        continue;
                    }
                    if (stepTok == "minerva") {
                        c.minerva = true;
                        continue;
                    }
                    ComboStep s{};
                    if (!ParseStep(stepTok, s)) return false;
                    c.steps.push_back(std::move(s));
                }
                if (c.steps.empty()) return false;
                if (!c.stepDamage.empty() && c.stepDamage.size() != c.steps.size() + 1) return false;
                combos.push_back(std::move(c));
            } else {
                return false;
            }
        }
        // Execution safety net: never hand the tactical engine a route it
        // cannot actually perform. A combo is dropped (not fatal) when any
        // step has no move row, presses a different input than the row
        // registers, would be pressed after the previous move's active
        // window closed (unless it is a listed late gatling), spends Heat the route does not account for, or
        // carries per-step damage that does not sum to the route total.
        std::vector<GeneratedCombo> valid;
        valid.reserve(combos.size());
        for (const auto& c : combos) {
            bool ok = true;
            const FighterMove* prev = Move(c.starter.c_str());
            int heatSum = 0;
            for (const auto& s : c.steps) {
                if (prev && prev->lastActive > 0 && s.minFrame > prev->lastActive &&
                    !prev->AllowsLate(s.state, s.minFrame)) ok = false;
                if (s.motion == "J" || s.motion == "HJ") {
                    prev = nullptr;
                    continue;
                }
                if (s.motion == "RC") {
                    // Rapid Cancel press: no move row, spends 50 Heat (accounted
                    // in the route total), and the follow-up starts from neutral.
                    heatSum += 50;
                    prev = nullptr;
                    continue;
                }
                if (s.motion == "LK") {
                    // Link wait: no press, no move row, no Heat; the next
                    // attack is pressed from neutral after full recovery.
                    if (s.state != "Link" || s.button != 0) ok = false;
                    prev = nullptr;
                    continue;
                }
                if (s.motion == "66") {
                    // Micro-dash bridge: no move row, no Heat; the follow-up is
                    // pressed during the dash, so no active-window check applies.
                    prev = nullptr;
                    continue;
                }
                if (s.motion == "OD") {
                    // Overdrive activation press: no move row, no Heat (gated
                    // separately on the OD gauge at selection time).
                    prev = nullptr;
                    continue;
                }
                const FighterMove* mv = Move(s.state.c_str());
                if (!mv) { ok = false; break; }
                if (mv->button && mv->button != s.button) ok = false;
                if (s.motion == "N" && mv->button && mv->dir != s.dir) ok = false;
                heatSum += mv->heat;
                prev = mv;
                if (!ok) break;
            }
            if (ok && heatSum != c.heat) ok = false;
            if (ok && !c.stepDamage.empty()) {
                int sum = 0;
                for (int d : c.stepDamage) sum += d;
                if (sum != c.damage) ok = false;
            }
            if (ok) valid.push_back(c);
        }
        combos.swap(valid);
        return file.eof() && !moves.empty();
    }
};
