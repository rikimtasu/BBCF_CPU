#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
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
    bool isHeadInv = false;
    bool isFootInv = false;
    bool isProjInv = false;
    bool isThrowInv = false;
    bool hasGuardPoint = false;
    bool ignoresBurst = false;
    bool dealsChip = false;
    bool isAirUnblock = false;
    bool spawnsDelayedHit = false;
    bool leavesGround = false;
    int buffsSlot = 0;    // StoreValue(2, slot, 0, >0): e.g. Es Chage -> 31
    int requiredSlot = 0; // Move_Condition SLOT_4..11 / SLOT_31..34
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

// Compact replay-mined preferences exported by the Go build.  Scores are
// evidence only.  The normal move/route safety checks still decide whether a
// choice is executable, and the profile is never consulted for punish or
// defensive decisions.
struct GhostProfile {
    std::unordered_map<std::string, int> moveScores;
    std::unordered_map<std::string, int> transitionScores;
    int replays = 0; // zero when the profile predates coverage rows
    int dated = 0;
    std::unordered_map<std::string, int> matchups;

    int MoveScore(const FighterMove& move) const;
    int TransitionScore(const FighterMove& from, const FighterMove& to) const;
};

// Replay scores are empirical preferences, not tactical objectives. The mined
// score's scale grows with replay count, and most shipped values exceed 120;
// a hard cap flattened those high-confidence preferences into the same bonus.
// Compress scores on a smooth 120-point scale, retaining distinctions above
// the old cap without increasing the maximum influence on tactical scoring.
inline int GhostScoreBias(int score, int weight) {
    if (score <= 0 || weight <= 0) return 0;
    const int cappedWeight = (std::min)(100, weight);
    const int64_t positiveScore = score;
    const int shrunkScore = static_cast<int>(120LL * positiveScore / (positiveScore + 120));
    return shrunkScore * cappedWeight / 100;
}

// Keep profile data and its influence setting together at selection callsites.
struct GhostStyle {
    const GhostProfile* profile = nullptr;
    int weight = 0;

    int MoveBias(const FighterMove& move) const {
        return profile ? GhostScoreBias(profile->MoveScore(move), weight) : 0;
    }

    int TransitionBias(const FighterMove& from, const FighterMove& to) const {
        return profile ? GhostScoreBias(profile->TransitionScore(from, to), weight) : 0;
    }
};

inline const char* GhostButtonName(int button) {
    switch (button) {
        case 16: return "A";
        case 32: return "B";
        case 64: return "C";
        case 128: return "D";
        default: return "";
    }
}

inline std::string GhostMoveToken(const FighterMove& move) {
    const char* button = GhostButtonName(move.button);
    if (!button || !button[0] || move.dir < 1 || move.dir > 9) return {};
    std::string token;
    if (move.isAir) token = "j.";
    if (move.motion != "N") {
        token += move.motion;
    } else if (move.isAir) {
        // Replay input mining uses j.B/j.C for neutral and up-direction
        // air normals, and keeps only the meaningful 2/4/6 variants.
        if (move.dir == 1 || move.dir == 2 || move.dir == 3) token += "2";
        else if (move.dir == 4 || move.dir == 6) token += std::to_string(move.dir);
    } else {
        token += std::to_string(move.dir == 1 ? 2 : move.dir);
    }
    token += button;
    return token;
}

inline int GhostProfile::MoveScore(const FighterMove& move) const {
    const auto it = moveScores.find(GhostMoveToken(move));
    return it == moveScores.end() ? 0 : it->second;
}

inline int GhostProfile::TransitionScore(const FighterMove& from, const FighterMove& to) const {
    const std::string key = GhostMoveToken(from) + "\t" + GhostMoveToken(to);
    const auto it = transitionScores.find(key);
    return it == transitionScores.end() ? 0 : it->second;
}

inline size_t ReadGhostProfiles(std::istream& input,
                                std::unordered_map<std::string, GhostProfile>& profiles) {
    size_t rows = 0;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> fields;
        std::istringstream row(line);
        for (std::string field; std::getline(row, field, '\t');) fields.push_back(field);
        const auto validCode = [](const std::string& code) {
            return code.size() == 2 && code[0] >= 'a' && code[0] <= 'z' &&
                   code[1] >= 'a' && code[1] <= 'z';
        };
        if (fields.size() < 2 || !validCode(fields[1])) continue;

        int score = 0;
        int count = 0;
        double winRate = 0.0;
        try {
            const auto parseInt = [](const std::string& text, int& value) {
                size_t used = 0;
                value = std::stoi(text, &used);
                return used == text.size();
            };
            if (fields[0] == "H") {
                int total, dated;
                if (fields.size() < 6 || fields.size() > 4 + 2 * 36 || fields.size() % 2 ||
                    !parseInt(fields[2], total) || total <= 0 ||
                    !parseInt(fields[3], dated) || dated < 0 || dated > total) continue;
                std::unordered_map<std::string, int> matchups;
                int remaining = total;
                for (size_t i = 4; i < fields.size(); i += 2) {
                    if (!validCode(fields[i]) || !parseInt(fields[i + 1], count) ||
                        count <= 0 || count > remaining || !matchups.emplace(fields[i], count).second) {
                        remaining = -1;
                        break;
                    }
                    remaining -= count;
                }
                if (remaining != 0) continue;
                auto& profile = profiles[fields[1]];
                profile.replays = total;
                profile.dated = dated;
                profile.matchups.swap(matchups);
                continue; // only M/T rows count as preferences
            }
            if (fields.size() != 7 || (fields[0] != "M" && fields[0] != "T")) continue;
            const auto parseRate = [](const std::string& text, double& value) {
                size_t used = 0;
                value = std::stod(text, &used);
                return used == text.size() && std::isfinite(value) && value >= 0.0 && value <= 1.0;
            };
            if (!parseInt(fields[fields[0] == "M" ? 3 : 4], score) ||
                !parseRate(fields[fields[0] == "M" ? 4 : 5], winRate) ||
                !parseInt(fields[fields[0] == "M" ? 5 : 6], count)) continue;
        } catch (...) {
            continue;
        }
        if (score <= 0 || count <= 0 || count > 1000000000) continue;

        GhostProfile& profile = profiles[fields[1]];
        if (fields[0] == "M" && !fields[2].empty() && fields[2].size() <= 24 &&
            (fields[6] == "normal" || fields[6] == "special" || fields[6] == "super")) {
            profile.moveScores[fields[2]] = score;
            ++rows;
        } else if (fields[0] == "T" && !fields[2].empty() && fields[2].size() <= 24 &&
                   !fields[3].empty() && fields[3].size() <= 24) {
            profile.transitionScores[fields[2] + "\t" + fields[3]] = score;
            ++rows;
        }
    }
    return rows;
}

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
    GhostProfile ghostProfile;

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

    // Mid-range / tip-range hit-confirm special cancel: when no recorded combo
    // fits the live spacing (e.g. Es 5C at dx=320k, or 6A overhead confirm) and
    // no normal gatling reaches, convert into a verified reachable special/super!
    const FighterMove* SpecialHitCancelEnder(const FighterMove& from, int distance, int stun, bool crouching,
                                             int heat, int enemyHP, bool flowActive, uint16_t lastInput) const {
        const FighterMove* bestFree = nullptr;
        const FighterMove* bestPaid = nullptr;
        for (const auto& name : from.hitCancels) {
            const auto* m = Move(name.c_str());
            if (!m || m->isAir || m->isFollowup || !m->button || m->motion == "N" || m->isCmdThrow ||
                m->damage <= 0 || m->heat * 100 > heat || (m->heat > 0 && m->heat != 50) ||
                (crouching && m->whiffsCrouching) || name == from.state) continue;
            if (m->FramesToContact(lastInput) > stun + 2) continue;
            const int lunge = (std::max)(0, m->fwdMove);
            const int64_t effDx = (std::max)(int64_t(0), int64_t(distance) - lunge);
            const bool reaches = (m->rangeUse == RangeUse::None || m->isProj)
                ? (effDx + kOppHurtboxHalfWidth >= m->nearReach && effDx <= m->reach)
                : m->InRange(effDx);
            if (!reaches) continue;
            if (m->heat == 0) {
                const int candScore = m->damage + (m->isHKD ? 250 : 0) - (m->isProj ? 180 : 0);
                const int curScore = bestFree ? (bestFree->damage + (bestFree->isHKD ? 250 : 0) - (bestFree->isProj ? 180 : 0)) : -100000;
                if (!bestFree || candScore > curScore) bestFree = m;
            } else {
                if (!bestPaid || m->damage > bestPaid->damage) bestPaid = m;
            }
        }
        if (bestPaid) {
            const int paidEff = flowActive ? bestPaid->damage * 11 / 10 : bestPaid->damage;
            const int freeEff = bestFree ? (flowActive ? bestFree->damage * 11 / 10 : bestFree->damage) : 0;
            const bool paidKills = enemyHP > 0 && paidEff >= enemyHP && freeEff < enemyHP;
            if (paidKills || (!bestFree && (bestPaid->damage >= 1800 || heat >= 8500)) ||
                (heat >= 9000 && bestFree && bestPaid->damage >= bestFree->damage + 1200)) {
                return bestPaid;
            }
        }
        return bestFree;
    }

    // Win-first resource-aware combo selector:
    // - Conserves Heat whenever a meterless route already kills cleanly.
    // - Always spends Heat/OD when it secures an immediate lethal kill.
    // - On non-lethal hits, prefers hard-knockdown (HKD) routes within 5% damage
    //   tolerance, only spends Heat for meaningful damage/kill-setup gains (or near
    //   meter cap), and preserves Overdrive/Burst unless OD kills or delivers a
    //   major comeback/finishing damage spike.
    const GeneratedCombo* SelectCombo(const std::string& starter, int target, int heat, int enemyHP,
                                      bool flowActive, bool puppetReady, bool odReady,
                                      bool counterHit, bool cornerNear = false, int64_t contact = -1,
                                      int wallGap = kCornerBoundX, bool selfLowHP = false) const {
        // `contact` is the live separation at the starter's contact;
        // the activation spacing it came from lies within one starter
        // lunge above it (see FitsContactRange).
        const FighterMove* starterContactMove = Move(starter.c_str());
        const int64_t starterFwd = starterContactMove ? starterContactMove->fwdMove : 0;
        const int starterDmg = starterContactMove ? starterContactMove->damage : 0;
        const auto eligibleBase = [&](const GeneratedCombo& c) {
            return (puppetReady || !RouteUsesPuppet(c)) &&
                   (counterHit || !RouteUsesCounter(c)) && (cornerNear || !RouteUsesCorner(c)) &&
                   (puppetReady || !c.minerva) && (contact < 0 || c.FitsContactRange(contact, starterFwd, wallGap));
        };
        const auto pickClass = [&](bool paid, int tierHeat, bool allowOD) {
            const GeneratedCombo* best = nullptr;
            const GeneratedCombo* bestHKD = nullptr;
            for (const auto& c : combos) {
                if (c.starter != starter || c.target != target || c.heat * 100 > heat) continue;
                if (!eligibleBase(c)) continue;
                if (RouteUsesOD(c) != allowOD) continue;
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
        const auto pickBestForODFlag = [&](bool allowOD) -> const GeneratedCombo* {
            int paidHeat = -1;
            int cheapestHeat = 1000;
            for (const auto& c : combos) {
                if (c.starter != starter || c.target != target || c.heat * 100 > heat) continue;
                if (!eligibleBase(c) || RouteUsesOD(c) != allowOD) continue;
                if (c.heat > 0) {
                    if (c.heat > paidHeat) paidHeat = c.heat;
                    if (c.heat < cheapestHeat) cheapestHeat = c.heat;
                }
            }
            const GeneratedCombo* bestFree = pickClass(false, 0, allowOD);
            const GeneratedCombo* bestPaid = paidHeat > 0 ? pickClass(true, paidHeat, allowOD) : nullptr;
            if (!bestPaid) return bestFree;
            if (!bestFree) return bestPaid;

            // Cheapest paid tier within 5%/120 tolerance of the top tier wins.
            {
                const auto* topPaid = bestPaid;
                const int tol = (std::max)(120, topPaid->damage / 20);
                for (int tier = cheapestHeat; tier < paidHeat; ++tier) {
                    const auto* cand = pickClass(true, tier, allowOD);
                    if (cand && cand->damage >= topPaid->damage - tol) { bestPaid = cand; break; }
                }
            }

            const int freeRem = bestFree->DamageAfterStarter(starterDmg, flowActive);
            const int paidRem = bestPaid->DamageAfterStarter(starterDmg, flowActive);
            // Free route already kills cleanly: always conserve Heat.
            if (enemyHP > 0 && freeRem >= enemyHP + 120) return bestFree;
            // Paid route alone secures a lethal kill: always cash out Heat.
            if (enemyHP > 0 && paidRem >= enemyHP + 120) return bestPaid;
            // Never spend Heat on a lower-or-equal-damage route.
            if (bestFree->damage >= bestPaid->damage) return bestFree;

            // Non-lethal Heat economy: spend Heat when it adds real damage
            // (>= max(400, 15% of free route)), puts opponent into 1-touch kill range,
            // or when Heat is nearly capped (>= 85%) so we don't waste meter gain.
            const int minGain = (heat >= 8500) ? 200 : (std::max)(400, bestFree->damage * 15 / 100);
            const bool setsUpKill = enemyHP > 0 && (enemyHP - paidRem <= 2000) && (enemyHP - freeRem > 2800);
            if (bestPaid->damage >= bestFree->damage + minGain || setsUpKill) return bestPaid;
            return bestFree;
        };

        const GeneratedCombo* bestNoOD = pickBestForODFlag(false);
        if (!odReady) return bestNoOD;

        const GeneratedCombo* bestOD = pickBestForODFlag(true);
        if (!bestOD) return bestNoOD;
        if (!bestNoOD) return bestOD;

        // Preserve Burst/Overdrive unless an OD route kills cleanly (when non-OD doesn't)
        // or delivers a decisive comeback/finishing damage jump.
        const int noODRem = bestNoOD->DamageAfterStarter(starterDmg, flowActive);
        const int odRem = bestOD->DamageAfterStarter(starterDmg, flowActive);
        if (enemyHP > 0 && noODRem >= enemyHP + 120) return bestNoOD;
        if (enemyHP > 0 && odRem >= enemyHP + 120) return bestOD;
        if ((selfLowHP || (enemyHP > 0 && enemyHP <= 4500)) && bestOD->damage >= bestNoOD->damage + 700) {
            return bestOD;
        }
        return bestNoOD;
    }

    const FighterMove* Starter(int distance, int availableFrames, bool crouching, int heat, bool neutral,
                               int retreatPerFrame = 0, int* maxReach = nullptr,
                               bool preferLow = false, uint32_t varietySalt = 0,
                               bool cornerNear = false, const GhostStyle* ghost = nullptr) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        if (maxReach) *maxReach = 0;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.button || m.motion != "N" || m.heat != 0 || m.startup > availableFrames) continue;
            // Opener scoring must not assume a counter hit; CH routes are only
            // reachable through SelectCombo's counter latch.
            const auto* c = Combo(m.state, crouching, heat, false, cornerNear);
            if (crouching && m.whiffsCrouching && !c) continue;
            const bool atTip = m.preferredPoke && distance >= m.reach * 3 / 4;
            const bool atMid = m.preferredPoke && distance >= m.reach * 3 / 5;
            if (neutral && (m.onBlock < (atTip ? -12 : -9) || (m.onBlock == 999 && !c))) continue;
            if (m.rangeUse != RangeUse::None && (m.minY > 0 || m.maxY < 0)) continue;
            const int reach = (m.rangeUse == RangeUse::None ? m.reach : m.maxX) - retreatPerFrame * m.startup;
            if (maxReach) *maxReach = (std::max)(*maxReach, reach);
            if (!m.InRange(distance + retreatPerFrame * m.startup)) continue;
            int score = (c ? 450 : (!m.hitCancels.empty() ? 150 : 0)) +
                (std::min)(m.damage, 1800) / 4 - m.startup * (neutral ? 24 : 8);
            if (preferLow && m.isLow) score += 230;
            if (neutral && m.preferredPoke) score += atTip ? 240 : (atMid ? 50 : 0);
            if (neutral && !preferLow && ghost) {
                score += ghost->MoveBias(m);
            }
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
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.isOverhead || !m.button || m.heat * 100 > heat || m.startup > maxStartup) continue;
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
            if (!m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.button || m.motion != "N" || m.heat != 0) continue;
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
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.isCmdThrow || !m.button || m.heat * 100 > heat || m.startup > maxStartup) continue;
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
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.isInvuln || !m.button || m.damage <= 0 || m.heat * 100 > heat) continue;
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
        int bestScore = -100000;
        const int maxStartup = distance >= 560000 ? 28 : 22;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.isProj || !m.button || m.heat > 0 || m.heat * 100 > heat || m.startup > maxStartup) continue;
            if (m.onBlock != 999 && m.onBlock < -12) continue;
            if (m.rangeUse != RangeUse::None && m.rangeUse != RangeUse::Zoning) continue;
            if (distance > m.reach) continue;
            const int score = (m.onBlock != 999 ? m.onBlock * 12 : -60) - m.startup * 6;
            if (!best || score > bestScore) { best = &m; bestScore = score; }
        }
        return best;
    }

    // SkillEstRange is relative to the attacker, including vertical dead zones.
    // Check both the current position and the projected position at startup.
    const FighterMove* RangedMove(RangeUse use, int dx, int relY, int closingSpeed,
                                  bool inAir, int preferredDir = 0, const GhostStyle* ghost = nullptr) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        const int speed = (std::max)(-18000, (std::min)(18000, closingSpeed));
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.rangeUse != use || m.isAir != inAir || m.isFollowup || m.requiredSlot != 0 || !m.button || m.heat || !m.InRange(dx, relY)) continue;
            if (!m.InRange(dx - speed * m.startup, relY)) continue;
            int score = -m.startup * 20;
            if (ghost) score += ghost->MoveBias(m);
            const bool preferred = m.dir == preferredDir;
            const bool bestPreferred = best && best->dir == preferredDir;
            if (!best || (preferred != bestPreferred ? preferred : score > bestScore)) {
                best = &m;
                bestScore = score;
            }
        }
        return best;
    }

    // Meterless ground special install/buff move (gauge slots 31..34, e.g. Es Chage 214D,
    // Bullet CompulsionHeatUp 214D; excludes internal stance flags 4..11 and ultra-slow 100F+ charges).
    const FighterMove* BuffMove(int heat = 0) const {
        const FighterMove* best = nullptr;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || m.buffsSlot < 31 || m.damage > 0 ||
                m.motion == "N" || !m.button || m.heat * 100 > heat || m.startup > 60) continue;
            if (!best || m.startup < best->startup) best = &m;
        }
        return best;
    }

    // Grounded foot-invulnerable low-crush move in range (e.g. Es 6A).
    const FighterMove* LowCrush(int distance, int maxStartup, int heat) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.isFootInv || !m.button ||
                m.damage <= 0 || m.heat * 100 > heat || m.startup > maxStartup) continue;
            const int effDx = (std::max)(0, distance - (std::max)(0, m.fwdMove));
            if (!m.InRange(effDx)) continue;
            const int score = m.damage - m.startup * 25 + (m.motion == "N" ? 120 : 0);
            if (!best || score > bestScore) { best = &m; bestScore = score; }
        }
        return best;
    }

    // Grounded projectile-invulnerable move in range to punish fireballs on reaction.
    const FighterMove* ProjInvPunish(int distance, int maxStartup, int heat) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (m.isAir || m.isFollowup || m.requiredSlot != 0 || !m.isProjInv || !m.button ||
                m.damage <= 0 || m.heat * 100 > heat || m.startup > maxStartup) continue;
            const int effDx = (std::max)(0, distance - (std::max)(0, m.fwdMove));
            if (!m.InRange(effDx)) continue;
            const int score = m.damage - m.startup * 20 - m.heat * 15;
            if (!best || score > bestScore) { best = &m; bestScore = score; }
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
                    if (link == "headinv") { m.isHeadInv = true; continue; }
                    if (link == "footinv") { m.isFootInv = true; continue; }
                    if (link == "projinv") { m.isProjInv = true; continue; }
                    if (link == "throwinv") { m.isThrowInv = true; continue; }
                    if (link == "guardpoint") { m.hasGuardPoint = true; continue; }
                    if (link == "noburst") { m.ignoresBurst = true; continue; }
                    if (link == "chip") { m.dealsChip = true; continue; }
                    if (link == "airunblock") { m.isAirUnblock = true; continue; }
                    if (link == "delayed") { m.spawnsDelayedHit = true; continue; }
                    if (link == "leavesground") { m.leavesGround = true; continue; }
                    if (tag == "buff" && colon != std::string::npos) {
                        std::istringstream value(link.substr(colon + 1));
                        if (!(value >> m.buffsSlot) || !value.eof() || m.buffsSlot <= 0) return false;
                        continue;
                    }
                    if (tag == "reqslot" && colon != std::string::npos) {
                        std::istringstream value(link.substr(colon + 1));
                        if (!(value >> m.requiredSlot) || !value.eof() || m.requiredSlot <= 0) return false;
                        continue;
                    }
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
