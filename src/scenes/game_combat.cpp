#include "scenes/game_internal.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace GameSceneMod {

namespace {

constexpr float PI_F = 3.14159265f;

float dist2(float x0, float y0, float x1, float y1) {
    return std::hypot(x1 - x0, y1 - y0);
}

void dropAllHeldItems(LocalPlayerActor& actor) {
    static const float offs[3][2] = { {-14,6}, {14,6}, {0,-12} };
    int cnt = 0;
    for (int i = 0; i < 3; ++i) {
        if (!actor.state.inventory[i].valid) continue;
        InventoryItem copy = actor.state.inventory[i];
        actor.state.inventory[i] = InventoryItem{};
        char uid[48]; std::snprintf(uid, sizeof(uid), "drop_%d_%d", actor.slotIndex, g_game.projSeq++);
        spawnRoomLoot(uid, LootSpawnState::Kind::Item,
                      actor.state.x + offs[cnt % 3][0], actor.state.y + offs[cnt % 3][1],
                      copy.id, 1, copy.uses, true);
        cnt++;
    }
}

void addCircleFx(float x, float y, float r0, float r1, uint32_t col, uint32_t strokeCol, float ms) {
    TransientFx fx;
    fx.kind = TransientFx::Kind::CircleRing;
    fx.x = x; fx.y = y; fx.r0 = r0; fx.r1 = r1;
    fx.color = col; fx.color2 = strokeCol;
    fx.lifeMs = ms; fx.maxLifeMs = ms;
    g_game.fxList.push_back(fx);
}

void addLightningFx(float x0, float y0, float x1, float y1) {
    TransientFx fx;
    fx.kind = TransientFx::Kind::Lightning;
    fx.x = x0; fx.y = y0; fx.x1 = x1; fx.y1 = y1;
    fx.color = 0x6ef3ff;
    fx.lifeMs = 170.0f; fx.maxLifeMs = 170.0f;
    g_game.fxList.push_back(fx);
}

void addSlashArcFx(float x, float y, float r, float a0, float a1, uint32_t col) {
    TransientFx fx;
    fx.kind = TransientFx::Kind::SlashArc;
    fx.x = x; fx.y = y; fx.r0 = r; fx.a0 = a0; fx.a1 = a1;
    fx.color = col;
    fx.lifeMs = 140.0f; fx.maxLifeMs = 140.0f;
    g_game.fxList.push_back(fx);
}

void broadcastItemFx(const LocalPlayerActor& actor, const std::string& itemId,
                     float x, float y, bool hasTarget = false, float tx = 0.0f, float ty = 0.0f, int roll = -1) {
    if (g_net.mode == Net::Mode::Solo || !g_game.currentRoom) return;
    Net::Json ev = Net::Json::object();
    ev.set("peerId", actor.state.id);
    ev.set("gx", g_game.currentRoom->gx);
    ev.set("gy", g_game.currentRoom->gy);
    ev.set("x", x); ev.set("y", y);
    ev.set("angle", actor.state.aimAngle);
    ev.set("weaponId", itemId);
    if (hasTarget) { ev.set("tx", tx); ev.set("ty", ty); }
    if (roll >= 0) ev.set("roll", roll);
    g_net.broadcastAttack(ev);
}

} // namespace

void damagePlayer(LocalPlayerActor& actor, int rawDmg, bool fromBurn) {
    if (actor.state.name == "ADMIN" || g_net.localName == "ADMIN") return;
    if (actor.invulnMs > 0.0f || actor.dodgeMs > 0.0f || actor.state.downed) return;
    if (!fromBurn && StatusEffects::has(actor.state.statusEffects, StatusEffectId::Giant)) return;

    int coreIdx = Inventory::hasArtifact(actor.state.inventory, "everheart_core");
    if (coreIdx != -1) {
        Inventory::consumeUse(actor.state.inventory, coreIdx, 1);
        actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + 2);
        actor.invulnMs = 800.0f;
        g_audio.playSfx(SfxId::Heal);
        spawnParticles(actor.state.x, actor.state.y, 0xff47b6, 10);
        showToast("Everheart Core blocked & healed!", 0xff47b6);
        return;
    }

    int glassIdx = Inventory::hasArtifact(actor.state.inventory, "glass_heart");
    if (glassIdx != -1) {
        Inventory::consumeUse(actor.state.inventory, glassIdx, 1);
        actor.invulnMs = 700.0f;
        g_audio.playSfx(SfxId::BreakItem);
        showToast("Glass Heart absorbed the hit!", 0xa5f3fc);
        return;
    }

    int dmg = rawDmg;
    if (StatusEffects::has(actor.state.statusEffects, StatusEffectId::Fragile)) dmg += 1;
    if (actor.state.shield > 0) {
        int absorbed = std::min(actor.state.shield, dmg);
        actor.state.shield -= absorbed;
        dmg -= absorbed;
    }
    actor.state.hp = std::max(0, actor.state.hp - dmg);
    actor.invulnMs = 750.0f;
    actor.hitFlashMs = 120.0f;
    g_audio.playSfx(SfxId::PlayerHurt);
    triggerCameraShake(130.0f, 1.8f);

    if (actor.state.hp > 0) return;

    // On zero HP
    if (g_game.isTutorial) {
        actor.state.hp = actor.state.maxHp;
        actor.state.stamina = actor.state.maxStamina;
        actor.state.statusEffects.erase(
            std::remove_if(actor.state.statusEffects.begin(), actor.state.statusEffects.end(),
                           [](const ActiveStatusEffect& e) { return !e.isPositive; }),
            actor.state.statusEffects.end()
        );
        actor.invulnMs = 1800.0f;
        actor.state.x = g_game.currentRoom->connections.west ? 32.0f : 88.0f;
        actor.state.y = (g_game.currentRoom->connections.south && !g_game.currentRoom->connections.west) ? 142.0f : 88.0f;
        g_audio.playSfx(SfxId::Heal);
        spawnParticles(actor.state.x, actor.state.y, 0x66ffd9, 10);
        showToast("Respawned in room! Full HP restored.", 0x66ffd9);
        return;
    }

    int totemIdx = -1;
    for (int i = 0; i < 3; ++i) {
        if (actor.state.inventory[i].valid &&
            (actor.state.inventory[i].id == "revive_totem" || actor.state.inventory[i].id == "necromancy_altar")) {
            totemIdx = i; break;
        }
    }
    if (totemIdx != -1) {
        std::string nm = actor.state.inventory[totemIdx].name;
        Inventory::consumeUse(actor.state.inventory, totemIdx, 1);
        actor.state.hp = 6;
        actor.invulnMs = 1500.0f;
        g_audio.playSfx(SfxId::Heal);
        showToast(nm + " saved you!", 0xffe066);
        return;
    }

    if (g_localCoopActive) {
        actor.state.downed = true;
        actor.state.downedTimerMs = 20000.0f;
        bool anyAlive = false;
        for (const auto& lp : g_game.localPlayers) if (!lp.state.downed) anyAlive = true;
        if (!anyAlive) triggerGameOver(false);
        else {
            dropAllHeldItems(actor);
            showToast(actor.state.name + " is down!", 0xff5d8f);
        }
        return;
    }

    if (g_net.mode == Net::Mode::Solo) {
        triggerGameOver(false);
        return;
    }

    actor.state.downed = true;
    actor.state.downedTimerMs = 20000.0f;
    bool anyRemoteAlive = false;
    for (const auto& kv : g_game.remotePlayers) if (!kv.second.snap.downed) anyRemoteAlive = true;
    if (!anyRemoteAlive) {
        Net::Json ev = Net::Json::object();
        ev.set("peerId", actor.state.id);
        ev.set("gx", g_game.currentRoom->gx); ev.set("gy", g_game.currentRoom->gy);
        ev.set("kind", "game_over");
        g_net.broadcastInteract(ev);
        triggerGameOver(false);
        return;
    }
    dropAllHeldItems(actor);
    showToast("You are downed! Wait for a revive!", 0xff5d8f);
}

void triggerStarBomb(float x, float y, bool visualOnly) {
    g_audio.playSfx(SfxId::Explosion);
    triggerCameraShake(180.0f, 1.8f);
    addCircleFx(x, y, 12.0f, 68.0f, 0xff9f1c, 0xffe066, 280.0f);
    spawnParticles(x, y, 0xffe066, 14);
    if (visualOnly) return;

    for (auto& e : g_game.enemies) {
        if (e.alive && dist2(x, y, e.x, e.y) <= 68.0f) damageEnemy(e, 10.0f);
    }
    for (auto& c : g_game.crates) {
        if (c.alive && dist2(x, y, c.x, c.y) <= 68.0f) smashCrate(c);
    }
    if (g_game.currentRoom && !g_game.currentRoom->secretRevealed) {
        const auto& conn = g_game.currentRoom->connections;
        if ((conn.secretNorth && y < 44.0f) || (conn.secretSouth && y > 132.0f) ||
            (conn.secretWest && x < 44.0f) || (conn.secretEast && x > 132.0f)) {
            g_game.currentRoom->secretRevealed = true;
            g_audio.playSfx(SfxId::Unlock);
            showToast("Secret passage opened!", 0xffe066);
            auto& ps = g_game.curPlayer();
            loadRoom(g_game.currentRoom->gx, g_game.currentRoom->gy, ps.x, ps.y);
        }
    }
}

void createPlayerProjectile(
    float x, float y, float angle, float speed, float damage, uint32_t color,
    bool homing, bool boomerang, int bouncesLeft, bool slows, bool bubbles,
    const std::string& ownerId, bool burns, bool cometBoost,
    float customLifeMs, bool slimeSplatter, bool healsAlly, int healAmount, bool freezes
) {
    ActiveProjectile pr;
    char uid[40]; std::snprintf(uid, sizeof(uid), "p_%d_%d", static_cast<int>(g_game.projSeq), g_game.projSeq);
    g_game.projSeq++;
    pr.uid = uid;
    pr.fromPlayer = true;
    pr.ownerId = ownerId;
    pr.x = x; pr.y = y;
    pr.startX = x; pr.startY = y;
    pr.vx = std::cos(angle) * speed;
    pr.vy = std::sin(angle) * speed;
    pr.damage = damage;
    pr.color = color;
    pr.lifeMs = (customLifeMs > 0.0f) ? customLifeMs : (boomerang ? 1200.0f : 1600.0f);
    pr.homing = homing;
    pr.boomerang = boomerang;
    pr.bouncesLeft = bouncesLeft;
    pr.slows = slows;
    pr.bubbles = bubbles;
    pr.burns = burns;
    pr.cometBoost = cometBoost;
    pr.slimeSplatter = slimeSplatter;
    pr.healsAlly = healsAlly;
    pr.healAmount = healAmount;
    pr.freezes = freezes;
    pr.textureKey = boomerang ? "item_dream_reaper" : (healsAlly ? "item_syringe" : "proj_orb");
    pr.rotateToVelocity = healsAlly;
    pr.rotation = healsAlly ? angle : 0.0f;
    pr.scale = healsAlly ? 0.9f : 1.0f;
    pr.fromRemoteEvent = (ownerId != g_game.localPlayers[0].state.id && !g_localCoopActive);
    g_game.projectiles.push_back(pr);
}

void createEnemyProjectile(
    float x, float y, float angle, float speed, int damage, uint32_t color,
    bool burns, const std::string& shooterUid,
    const std::string& texKey, float scale, float lifeMs,
    int bouncesLeft, bool homing, float spinSpeed,
    bool rotateToVel, float wobbleAmp, float wobbleFreq,
    float accel, float curveRate, bool sporeBurst,
    bool slimeSplatter, bool hasInflict,
    StatusEffectId inflict, float inflictMs
) {
    ActiveProjectile pr;
    char uid[32]; std::snprintf(uid, sizeof(uid), "ep_%d", g_game.projSeq++);
    pr.uid = uid;
    pr.fromPlayer = false;
    pr.ownerId = "enemy";
    pr.shooterUid = shooterUid;
    pr.x = x; pr.y = y;
    pr.vx = std::cos(angle) * speed;
    pr.vy = std::sin(angle) * speed;
    pr.damage = static_cast<float>(damage);
    pr.color = color;
    pr.burns = burns;
    pr.textureKey = texKey;
    pr.scale = scale;
    pr.lifeMs = lifeMs;
    pr.bouncesLeft = bouncesLeft;
    pr.homing = homing;
    pr.spinSpeed = spinSpeed;
    pr.rotateToVelocity = rotateToVel;
    pr.rotation = rotateToVel ? angle : 0.0f;
    pr.wobbleAmp = wobbleAmp;
    pr.wobbleFreq = wobbleFreq;
    pr.accel = accel;
    pr.curveRate = curveRate;
    pr.sporeBurst = sporeBurst;
    pr.slimeSplatter = slimeSplatter;
    pr.hasInflictEffect = hasInflict;
    pr.inflictEffect = inflict;
    pr.inflictDurationMs = inflictMs;
    g_audio.playSfx(SfxId::EnemyShoot);
    g_game.projectiles.push_back(pr);
}

void spawnWeaponAttack(float x, float y, float angle, const std::string& weaponId, const std::string& ownerId, bool isLocal) {
    if (weaponId == "syringe_shot") {
        g_audio.playSfx(SfxId::Shoot);
        createPlayerProjectile(x, y, angle, 240.0f, 0.0f, 0x66ffd9, false, false, 0, false, false, ownerId,
                               false, false, 1400.0f, false, true, 3);
        return;
    }

    const auto* w = Data::findWeapon(weaponId);
    if (!isLocal && w && (w->style == WeaponStyle::Flamethrower || w->style == WeaponStyle::BeamPrism)) {
        spawnParticles(x + std::cos(angle) * 24.0f, y + std::sin(angle) * 24.0f, w->color, 4);
        return;
    }

    bool isMelee = (weaponId == "unarmed") || (w && Data::isMeleeStyle(w->style));
    if (isMelee) {
        float dmg = w ? w->damage : 1.0f;
        float range = w ? w->range : 26.0f;
        bool isHeavy = w && (w->style == WeaponStyle::HeavySlam || w->style == WeaponStyle::HeavySword);
        bool cutsProj = w && (w->style == WeaponStyle::HeavySword);
        bool isSpin = w && (w->style == WeaponStyle::SpinFlail);
        bool isWhip = w && (w->style == WeaponStyle::WhipPull);

        if (isWhip) g_audio.playSfx(SfxId::Whip);
        else if (w && (w->style == WeaponStyle::EchoBlade || weaponId == "shadow_fork" || weaponId == "sun_rapier")) g_audio.playSfx(SfxId::Stab);
        else if (w && w->style == WeaponStyle::LightningHorn) g_audio.playSfx(SfxId::Lightning);
        else if (w && (w->style == WeaponStyle::HeavySlam || w->style == WeaponStyle::HoneySlam)) g_audio.playSfx(SfxId::HeavySlam);
        else g_audio.playSfx(SfxId::Slash);

        float sx = isSpin ? x : (x + std::cos(angle) * 16.0f);
        float sy = isSpin ? y : (y + std::sin(angle) * 16.0f);
        addSlashArcFx(x, y, isSpin ? range * 0.7f : 18.0f, isSpin ? 0.0f : (angle - 0.8f), isSpin ? 6.28f : (angle + 0.8f), w ? w->color : 0xffffff);

        if (cutsProj) {
            for (auto& pr : g_game.projectiles) {
                if (pr.alive && !pr.fromPlayer && dist2(sx, sy, pr.x, pr.y) <= range) {
                    if (weaponId == "astral_greatsword") {
                        pr.vx *= -1.2f; pr.vy *= -1.2f;
                        pr.lifeMs = std::max(pr.lifeMs, 1400.0f);
                        pr.color = 0x6ef3ff;
                    } else {
                        spawnParticles(pr.x, pr.y, 0xffd275, 4);
                        pr.alive = false;
                    }
                }
            }
        }

        if (!isLocal) return;

        bool hitAny = false;
        ActiveEnemy* firstHornHit = nullptr;
        for (auto& e : g_game.enemies) {
            if (!e.alive) continue;
            if (dist2(sx, sy, e.x, e.y) <= range) {
                if (w && w->style == WeaponStyle::LightningHorn) {
                    if (!firstHornHit) firstHornHit = &e;
                    hitAny = true;
                    continue;
                }
                if (w && (w->style == WeaponStyle::FrostBlade || w->style == WeaponStyle::HoneySlam)) e.slowedMs = 3000.0f;
                if (w && w->style == WeaponStyle::VenomBlade) { e.burningMs = 3000.0f; e.burnTickMs = 0.0f; }
                if (isWhip && !e.isBoss) {
                    float pullA = std::atan2(y - e.y, x - e.x);
                    float pd = std::min(20.0f, std::max(0.0f, dist2(e.x, e.y, x, y) - 18.0f));
                    e.x += std::cos(pullA) * pd;
                    e.y += std::sin(pullA) * pd;
                    resolveCircleWalls(e.x, e.y, 6.0f, true);
                }
                if (e.bubbledMs > 0.0f) e.bubbledMs = 0.0f;
                if (e.frozenMs > 0.0f) {
                    e.iceHits++;
                    if (e.iceHits >= 2) { e.frozenMs = 0.0f; spawnParticles(e.x, e.y, 0xbae6fd, 8); }
                }
                damageEnemy(e, dmg, isHeavy || weaponId == "shadow_fork", angle);
                hitAny = true;
            }
        }
        if (hitNyarlathotepArm(sx, sy, range, dmg)) hitAny = true;

        if (w && w->style == WeaponStyle::LightningHorn) {
            if (!firstHornHit) {
                float bestD = 999999.0f;
                for (auto& cand : g_game.enemies) {
                    if (!cand.alive) continue;
                    float d = dist2(x, y, cand.x, cand.y);
                    if (d < bestD) { bestD = d; firstHornHit = &cand; }
                }
                if (firstHornHit) { hitAny = true; addLightningFx(x, y, firstHornHit->x, firstHornHit->y); }
            }
            std::set<std::string> chained;
            ActiveEnemy* cur = firstHornHit;
            bool firstStrike = true;
            while (cur) {
                chained.insert(cur->uid);
                float cx = cur->x, cy = cur->y;
                damageEnemy(*cur, firstStrike ? dmg : 5.0f, firstStrike, angle);
                firstStrike = false;
                ActiveEnemy* nxt = nullptr;
                float bd = 999999.0f;
                for (auto& cand : g_game.enemies) {
                    if (!cand.alive || chained.count(cand.uid)) continue;
                    float d = dist2(cx, cy, cand.x, cand.y);
                    if (d < bd) { bd = d; nxt = &cand; }
                }
                if (nxt) addLightningFx(cx, cy, nxt->x, nxt->y);
                cur = nxt;
            }
        }

        if (w && w->style == WeaponStyle::EchoBlade) {
            for (auto& e : g_game.enemies) {
                if (e.alive && dist2(sx, sy, e.x, e.y) <= range) damageEnemy(e, dmg, true, angle);
            }
        }
        if (hitAny && w) {
            auto& actor = g_game.curActor();
            if (Inventory::consumeUse(actor.state.inventory, actor.state.activeSlot, 1)) {
                g_audio.playSfx(SfxId::BreakItem);
                showToast(std::string(w->name) + " broke!", 0xffe066);
            }
        }
        for (auto& c : g_game.crates) {
            if (c.alive && dist2(sx, sy, c.x, c.y) <= range) smashCrate(c);
        }
        return;
    }

    if (!w) return;
    if (weaponId == "starstring_bow" || weaponId == "eclipse_bow" || w->style == WeaponStyle::CometShot) g_audio.playSfx(SfxId::BowDraw);
    else if (weaponId == "thunder_rod" || weaponId == "spark_wand") g_audio.playSfx(SfxId::Lightning);
    else if (w->style == WeaponStyle::NecromancyStaff) g_audio.playSfx(SfxId::Necromancy);
    else if (weaponId == "slime_launcher") g_audio.playSfx(SfxId::SlimeJump);
    else if (w->style == WeaponStyle::BounceSpore) g_audio.playSfx(SfxId::SporePoof);
    else if (w->style != WeaponStyle::Flamethrower) g_audio.playSfx(SfxId::MagicShoot);

    float spdMult = ((g_game.floor.modifier == LevelModifierId::WildMagic) ? 1.2f : 1.0f) *
                    StatusEffects::getProjectileSpeedMultiplier(g_game.curPlayer().statusEffects);
    float spd = w->projectileSpeed * spdMult;

    if (weaponId == "frost_needle") {
        float cosA = std::cos(angle), sinA = std::sin(angle);
        addSlashArcFx(x + cosA * 12.0f, y + sinA * 12.0f, 14.0f, angle - 0.3f, angle + 0.3f, 0x9bf6ff);
        if (isLocal) {
            for (auto& e : g_game.enemies) {
                if (e.alive && dist2(x + cosA * 16.0f, y + sinA * 16.0f, e.x, e.y) <= 22.0f) damageEnemy(e, w->damage);
            }
        }
        createPlayerProjectile(x + cosA * 16.0f, y + sinA * 16.0f, angle, spd, w->damage, 0xe0f2fe,
                               false, false, 0, false, false, ownerId, false, false, 1600.0f, false, false, 3, true);
        return;
    }

    if (weaponId == "thunder_rod") {
        float ex = x + std::cos(angle) * w->range, ey = y + std::sin(angle) * w->range;
        float cosA = std::cos(angle), sinA = std::sin(angle);
        float len = w->range;
        for (float d = 8.0f; d <= w->range; d += 4.0f) {
            float px = x + cosA * d, py = y + sinA * d;
            if (isPointSolid(px, py, false)) { ex = px; ey = py; len = d; break; }
        }
        addLightningFx(x, y, ex, ey);
        if (isLocal) {
            for (auto& e : g_game.enemies) {
                if (!e.alive) continue;
                float dx = e.x - x, dy = e.y - y;
                float along = dx * cosA + dy * sinA;
                float perp = std::fabs(-sinA * dx + cosA * dy);
                if (along >= 0.0f && along <= len + 12.0f && perp <= (e.isBoss ? 22.0f : 16.0f)) damageEnemy(e, w->damage);
            }
        }
        return;
    }

    if (w->style == WeaponStyle::PrismBounce) {
        g_game.prismBeams.push_back({ ownerId, isLocal, x, y, angle, w->range, w->damage, 500.0f, 250.0f, 0.0f, {} });
        return;
    }

    if (w->style == WeaponStyle::FanSpread) {
        std::vector<float> offs = (weaponId == "spark_wand")
            ? std::vector<float>{ -PI_F/12, -PI_F/24, 0, PI_F/24, PI_F/12 }
            : std::vector<float>{ -0.24f, 0.0f, 0.24f };
        for (float o : offs) {
            createPlayerProjectile(x, y, angle + o, spd, w->damage, w->color, false, false, 0, false, false, ownerId);
            if (!g_game.projectiles.empty()) {
                auto& pr = g_game.projectiles.back();
                if (weaponId == "spark_wand") { pr.textureKey = "particle_spark"; pr.color = 0xfef08a; }
                else if (weaponId == "eclipse_bow") { pr.textureKey = "proj_arrow"; pr.rotateToVelocity = true; pr.rotation = angle + o; }
            }
        }
        return;
    }

    if (w->style == WeaponStyle::NecromancyStaff) {
        if (!isLocal) { spawnParticles(x, y, 0xc084fc, 8); return; }
        auto& actor = g_game.curActor();
        std::string sid = actor.state.inventory[actor.state.activeSlot].instanceId;
        g_game.skeletons.erase(std::remove_if(g_game.skeletons.begin(), g_game.skeletons.end(),
                                              [](const ActiveSkeleton& s) { return !s.alive; }), g_game.skeletons.end());
        bool used[4] = {};
        for (const auto& s : g_game.skeletons) if (s.staffInstanceId == sid && s.formationIndex >= 0 && s.formationIndex < 4) used[s.formationIndex] = true;
        int spawned = 0;
        static const float so[4][2] = { {-16,-12},{16,-12},{-16,12},{16,12} };
        for (int idx = 0; idx < 4; ++idx) {
            if (used[idx]) continue;
            float sx = std::max(24.0f, std::min(static_cast<float>(g_game.roomWidthPx - 24), x + so[idx][0]));
            float sy = std::max(24.0f, std::min(static_cast<float>(g_game.roomHeightPx - 24), y + so[idx][1]));
            char suid[32]; std::snprintf(suid, sizeof(suid), "sk_%d", g_game.projSeq++);
            g_game.skeletons.push_back({ suid, sid, actor.state.id, sx, sy, 10.0f, 10.0f, 0.0f, 0.0f, idx, false, true });
            spawnParticles(sx, sy, 0xc084fc, 5);
            spawned++;
        }
        if (spawned == 0) { showToast("All 4 skeletons are already active!", 0xc084fc); return; }
        g_audio.playSfx(SfxId::Heal);
        showToast("Raised skeletons!", 0xc084fc);
        if (Inventory::consumeUse(actor.state.inventory, actor.state.activeSlot, 1)) {
            g_audio.playSfx(SfxId::BreakItem);
            showToast(std::string(w->name) + " broke!", 0xffe066);
        }
        return;
    }

    int bounces = (w->style == WeaponStyle::BounceSpore && weaponId != "mushroom_staff") ? 2
                : (weaponId == "lunar_chakram") ? 2
                : (w->style == WeaponStyle::Boomerang) ? 4 : 0;
    createPlayerProjectile(x, y, angle, spd, w->damage, w->color,
                           w->style == WeaponStyle::HomingStaff, w->style == WeaponStyle::Boomerang,
                           bounces, w->style == WeaponStyle::FrostNeedle, w->style == WeaponStyle::Bubble,
                           ownerId, w->style == WeaponStyle::Fireball, w->style == WeaponStyle::CometShot,
                           1600.0f, weaponId == "slime_launcher");
    if (!g_game.projectiles.empty()) {
        auto& pr = g_game.projectiles.back();
        if (weaponId == "mushroom_staff") pr.splitSpore = true;
        else if (weaponId == "star_cannon") { pr.starShatter = true; pr.textureKey = "proj_star"; pr.scale = 1.15f; }
        else if (weaponId == "aurora_harp") { pr.isMusicNote = true; pr.textureKey = "proj_note_0"; }
        else if (weaponId == "void_orb") pr.voidRift = true;
        else if (weaponId == "lunar_chakram") { pr.lunarDisc = true; pr.textureKey = "proj_lunar_chakram"; }
        else if (weaponId == "celestial_scepter") pr.shockBlast = true;
        else if (weaponId == "starstring_bow") { pr.textureKey = "proj_arrow"; pr.rotateToVelocity = true; pr.rotation = angle; }
    }
}

void useConsumable(LocalPlayerActor& actor, int slotIdx) {
    const auto& item = actor.state.inventory[slotIdx];
    if (!item.valid || item.category != ItemCategory::Consumable) return;
    const std::string id = item.id;
    float modMult = (g_game.floor.modifier == LevelModifierId::LunarBloom) ? 1.5f : 1.0f;

    if (id == "heartdew_potion") {
        int heal = static_cast<int>(std::round(4.0f * modMult));
        actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + heal);
        g_game.healedAtAll = true;
        g_audio.playSfx(SfxId::Heal);
        spawnParticles(actor.state.x, actor.state.y, 0xff5d8f, 8);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("+" + std::to_string(heal) + " HP!", 0xff5d8f);
    } else if (id == "syringe") {
        int heal = static_cast<int>(std::round(3.0f * modMult));
        if (g_net.mode == Net::Mode::Solo && !g_localCoopActive) {
            actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + heal);
            g_game.healedAtAll = true;
            g_audio.playSfx(SfxId::Heal);
            showToast("+" + std::to_string(heal) + " HP!", 0x66ffd9);
        } else {
            g_audio.playSfx(SfxId::Shoot);
            createPlayerProjectile(actor.state.x, actor.state.y, actor.state.aimAngle, 240.0f, 0.0f, 0x66ffd9,
                                   false, false, 0, false, false, actor.state.id, false, false, 1400.0f, false, true, heal);
            broadcastItemFx(actor, "syringe_shot", actor.state.x, actor.state.y);
        }
    } else if (id == "fairy_dust") {
        actor.state.stamina = std::min(actor.state.maxStamina, actor.state.stamina + 2.0f);
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Moonblessed, 10000.0f);
        g_audio.playSfx(SfxId::Heal);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("Moonblessed & +2 Stamina!", 0x66ffd9);
    } else if (id == "moonmilk") {
        actor.state.shield = std::min(6, actor.state.shield + 3);
        g_audio.playSfx(SfxId::Pickup);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("+3 Moon Shield!", 0x70f8ff);
    } else if (id == "starlight_brew") {
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Starward, 15000.0f);
        g_audio.playSfx(SfxId::Heal);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("Starward: Deflecting bolts (15s)!", 0x6ef3ff);
    } else if (id == "starlight_flask") {
        actor.state.hp = actor.state.maxHp;
        g_game.healedAtAll = true;
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Starward, 15000.0f);
        g_audio.playSfx(SfxId::Heal);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("Full Heal + 15s Starward!", 0xffe066);
    } else if (id == "everheart_elixir") {
        if (!StatusEffects::has(actor.state.statusEffects, StatusEffectId::Vitality)) {
            actor.state.maxHp += 4; actor.state.hp += 4;
        }
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Vitality, 120000.0f);
        g_audio.playSfx(SfxId::Heal);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("+2 Max Hearts for 2m!", 0xff75c3);
    } else if (id == "star_bomb") {
        g_audio.playSfx(SfxId::Swing);
        createPlayerProjectile(actor.state.x, actor.state.y, actor.state.aimAngle, 220.0f, 0.0f, 0xffe066,
                               false, false, 0, false, false, actor.state.id, false, false, 520.0f);
        if (!g_game.projectiles.empty()) {
            g_game.projectiles.back().starBomb = true;
            g_game.projectiles.back().textureKey = "item_star_bomb";
            g_game.projectiles.back().scale = 1.05f;
        }
    } else if (id == "pocket_fireworks") {
        g_audio.playSfx(SfxId::Shoot);
        for (int i = 0; i < 16; ++i) {
            createPlayerProjectile(actor.state.x, actor.state.y, (2.0f * PI_F * i) / 16.0f, 210.0f, 2.0f, 0xff75c3,
                                   false, false, 1, false, false, actor.state.id);
        }
    } else if (id == "disco_prism") {
        static const uint32_t cols[5] = { 0xff5d8f, 0xffe066, 0x66ffd9, 0x6ef3ff, 0xc084fc };
        g_audio.playSfx(SfxId::Shoot);
        for (int i = 0; i < 16; ++i) {
            createPlayerProjectile(actor.state.x, actor.state.y, (2.0f * PI_F * i) / 16.0f, 200.0f, 2.0f, cols[i % 5],
                                   false, false, 2, false, false, actor.state.id);
        }
        showToast("Disco Prism!", 0xffe066);
    } else if (id == "revive_totem") {
        bool revived = false;
        if (g_localCoopActive) {
            for (auto& lp : g_game.localPlayers) {
                if (lp.state.downed) {
                    lp.state.downed = false;
                    lp.state.hp = std::max(4, lp.state.maxHp / 2);
                    lp.invulnMs = 1500.0f;
                    lp.state.gx = g_game.currentRoom->gx; lp.state.gy = g_game.currentRoom->gy;
                    lp.state.x = actor.state.x; lp.state.y = actor.state.y;
                    g_game.revivedAnyone = true;
                    g_audio.playSfx(SfxId::Heal);
                    showToast("Revived " + lp.state.name + "!", 0xffe066);
                    revived = true; break;
                }
            }
        } else if (g_net.mode != Net::Mode::Solo) {
            for (const auto& kv : g_game.remotePlayers) {
                if (kv.second.snap.downed) {
                    Net::Json ev = Net::Json::object();
                    ev.set("peerId", actor.state.id); ev.set("gx", kv.second.snap.gx); ev.set("gy", kv.second.snap.gy);
                    ev.set("kind", "revive"); ev.set("targetId", kv.first); ev.set("itemId", "revive_totem");
                    g_net.broadcastInteract(ev);
                    g_game.revivedAnyone = true;
                    g_audio.playSfx(SfxId::Heal);
                    showToast("Revived " + kv.second.snap.name + "!", 0xffe066);
                    revived = true; break;
                }
            }
        }
        if (!revived) { actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + 4); g_audio.playSfx(SfxId::Heal); }
    } else if (id == "necromancy_altar") {
        int revCnt = 0;
        if (g_localCoopActive) {
            for (auto& lp : g_game.localPlayers) {
                if (lp.state.downed) {
                    lp.state.downed = false;
                    lp.state.hp = std::max(4, lp.state.maxHp / 2);
                    lp.invulnMs = 1500.0f;
                    lp.state.gx = g_game.currentRoom->gx; lp.state.gy = g_game.currentRoom->gy;
                    lp.state.x = actor.state.x; lp.state.y = actor.state.y;
                    revCnt++;
                }
            }
        } else if (g_net.mode != Net::Mode::Solo) {
            for (const auto& kv : g_game.remotePlayers) if (kv.second.snap.downed) revCnt++;
            if (revCnt > 0) {
                Net::Json ev = Net::Json::object();
                ev.set("peerId", actor.state.id); ev.set("gx", g_game.currentRoom->gx); ev.set("gy", g_game.currentRoom->gy);
                ev.set("kind", "revive"); ev.set("targetId", "all"); ev.set("itemId", "necromancy_altar");
                g_net.broadcastInteract(ev);
            }
        }
        if (revCnt > 0) { g_game.revivedAnyone = true; g_audio.playSfx(SfxId::Heal); showToast("Necromancy Altar revived all allies!", 0xc084fc); }
        else { actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + 6); g_audio.playSfx(SfxId::Heal); }
    } else if (id == "lucky_backpack") {
        Inventory::consumeUse(actor.state.inventory, slotIdx, 1);
        std::string gid = (actor.state.hp <= 4) ? "heartdew_potion" : "starstring_bow";
        InventoryItem granted = Inventory::createItemInstance(gid);
        Inventory::addItemToSlots(actor.state.inventory, slotIdx, granted);
        g_audio.playSfx(SfxId::Unlock);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("Lucky Backpack: " + granted.name + "!", 0xffe066);
        return;
    } else if (id == "blink_scroll") {
        float destX = actor.state.x, destY = actor.state.y;
        float cosA = std::cos(actor.state.aimAngle), sinA = std::sin(actor.state.aimAngle);
        for (float d = 4.0f; d <= 68.0f; d += 4.0f) {
            float cx = actor.state.x + cosA * d, cy = actor.state.y + sinA * d;
            if (isPointSolid(cx, cy, true)) break;
            destX = cx; destY = cy;
        }
        broadcastItemFx(actor, id, actor.state.x, actor.state.y, true, destX, destY);
        spawnParticles(actor.state.x, actor.state.y, 0xc084fc, 10);
        actor.state.x = destX; actor.state.y = destY;
        actor.invulnMs = std::max(actor.invulnMs, 350.0f);
        spawnParticles(destX, destY, 0x6ef3ff, 12);
        g_audio.playSfx(SfxId::Pickup);
        showToast("Blink!", 0xc084fc);
    } else if (id == "grappling_hook") {
        float px = actor.state.x, py = actor.state.y;
        ActiveEnemy* best = nullptr;
        float bestScore = 1e9f;
        for (auto& e : g_game.enemies) {
            if (!e.alive) continue;
            float d = dist2(px, py, e.x, e.y);
            if (d > 140.0f || d < 14.0f) continue;
            float a = std::atan2(e.y - py, e.x - px);
            float diff = std::fabs(std::atan2(std::sin(a - actor.state.aimAngle), std::cos(a - actor.state.aimAngle)));
            if (diff < 0.7f && d + diff * 40.0f < bestScore) { bestScore = d + diff * 40.0f; best = &e; }
        }
        float ang = best ? std::atan2(best->y - py, best->x - px) : actor.state.aimAngle;
        float maxPull = best ? std::max(12.0f, dist2(px, py, best->x, best->y) - 10.0f)
                             : std::max(160.0f, std::hypot((float)g_game.roomWidthPx, (float)g_game.roomHeightPx));
        float destX = px, destY = py, hookX = px, hookY = py;
        bool wallHit = false;
        float stepSize = best ? 8.0f : 4.0f;
        float clampMaxX = std::max(156.0f, g_game.roomWidthPx - 20.0f);
        float clampMaxY = std::max(156.0f, g_game.roomHeightPx - 20.0f);
        for (float step = best ? 12.0f : 4.0f; step <= maxPull; step += stepSize) {
            float cx = std::clamp(px + std::cos(ang) * step, 20.0f, clampMaxX);
            float cy = std::clamp(py + std::sin(ang) * step, 20.0f, clampMaxY);
            if (isPointSolid(cx, cy, true)) { wallHit = true; hookX = cx; hookY = cy; break; }
            destX = cx; destY = cy; hookX = cx; hookY = cy;
        }
        broadcastItemFx(actor, id, px, py, true, hookX, hookY, (!best && wallHit) ? 1 : 0);
        TransientFx hook;
        hook.kind = TransientFx::Kind::Lightning;
        hook.x = px; hook.y = py; hook.x1 = hookX; hook.y1 = hookY;
        hook.color = 0xcbd5e1;
        hook.lifeMs = 140.0f; hook.maxLifeMs = 140.0f;
        g_game.fxList.push_back(hook);
        if (!best && wallHit) spawnParticles(hookX, hookY, 0xcbd5e1, 6);
        if (best || wallHit) g_audio.playSfx(SfxId::GrappleHit);
        g_audio.setGrappleReelActive(true);
        actor.invulnMs = std::max(actor.invulnMs, 400.0f);
        actor.grappleMs = 110.0f;
        actor.grappleFromX = px; actor.grappleFromY = py;
        actor.grappleToX = destX; actor.grappleToY = destY;
        actor.grappleHookX = hookX; actor.grappleHookY = hookY;
        actor.grappleAngle = ang;
        actor.grappleTargetUid = best ? best->uid : std::string();
        actor.grappleWallHit = wallHit;
        showToast(best ? "Grapple Slam!" : wallHit ? "Grappled to Wall!" : "Grappled!", 0xcbd5e1);
    } else if (id == "gravity_jar") {
        spawnParticles(actor.state.x, actor.state.y, 0x7c3aed, 16);
        g_audio.playSfx(SfxId::Unlock);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        for (auto& e : g_game.enemies) {
            if (!e.alive || e.isBoss) continue;
            float a = std::atan2(actor.state.y - e.y, actor.state.x - e.x);
            float pull = std::max(0.0f, std::min(54.0f, dist2(e.x, e.y, actor.state.x, actor.state.y) - 18.0f));
            e.x += std::cos(a) * pull; e.y += std::sin(a) * pull;
            resolveCircleWalls(e.x, e.y, 6.0f, true);
            e.slowedMs = std::max(e.slowedMs, 3500.0f);
        }
        showToast("Gravity Jar pulled foes in!", 0xc084fc);
    } else if (id == "chaos_dice") {
        int roll = std::rand() % 4;
        if (roll == 0) {
            for (auto& pr : g_game.projectiles) if (!pr.fromPlayer) pr.alive = false;
            actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + 1);
            addCircleFx(actor.state.x, actor.state.y, 10, 72, 0x66ffd9, 0x66ffd9, 320);
            g_audio.playSfx(SfxId::Heal);
            broadcastItemFx(actor, id, actor.state.x, actor.state.y, false, 0, 0, roll);
            showToast("Chaos: Bullets vanished!", 0x66ffd9);
        } else if (roll == 1) {
            g_audio.playSfx(SfxId::Shoot);
            for (int i = 0; i < 12; ++i) {
                createPlayerProjectile(actor.state.x, actor.state.y, (2.0f * PI_F * i) / 12.0f, 195.0f, 2.0f, 0xffe066,
                                       false, false, 2, false, false, actor.state.id);
            }
            broadcastItemFx(actor, id, actor.state.x, actor.state.y, false, 0, 0, roll);
            showToast("Chaos: Bouncing Barrage!", 0xffe066);
        } else if (roll == 2) {
            actor.state.hp = std::min(actor.state.maxHp, actor.state.hp + 3);
            StatusEffects::add(actor.state.statusEffects, StatusEffectId::Moonblessed, 10000.0f);
            g_audio.playSfx(SfxId::Heal);
            broadcastItemFx(actor, id, actor.state.x, actor.state.y, false, 0, 0, roll);
            showToast("Chaos: +3 HP & Moonblessed!", 0xff75c3);
        } else {
            ActiveEnemy* tgt = nullptr;
            for (auto& e : g_game.enemies) if (e.alive) { tgt = &e; break; }
            float tx = tgt ? tgt->x : actor.state.x + std::cos(actor.state.aimAngle) * 44.0f;
            float ty = tgt ? tgt->y : actor.state.y + std::sin(actor.state.aimAngle) * 44.0f;
            addLightningFx(tx, std::max(0.0f, ty - 90.0f), tx, ty);
            if (tgt) damageEnemy(*tgt, 7.0f);
            g_audio.playSfx(SfxId::Explosion);
            broadcastItemFx(actor, id, actor.state.x, actor.state.y, true, tx, ty, roll);
            showToast("Chaos: Arcane Lightning!", 0x6ef3ff);
        }
    } else if (id == "decoy_plush") {
        TransientFx dfx;
        dfx.kind = TransientFx::Kind::Decoy;
        dfx.x = actor.state.x; dfx.y = actor.state.y;
        dfx.lifeMs = 2600.0f; dfx.maxLifeMs = 2600.0f;
        g_game.fxList.push_back(dfx);
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Featherlight, 4000.0f);
        g_audio.playSfx(SfxId::Pickup);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("Decoy Plush armed (3s)!", 0xf49ac1);
    } else if (id == "titan_shroom") {
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Giant, 8000.0f);
        g_audio.playSfx(SfxId::Unlock);
        triggerCameraShake(120.0f, 1.5f);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("TITAN MODE! Stomp enemies (8s)!", 0xff9f1c);
    } else if (id == "chrono_hourglass") {
        for (auto& e : g_game.enemies) {
            if (!e.alive) continue;
            if (e.isBoss) e.slowedMs = std::max(e.slowedMs, 5000.0f);
            else e.bubbledMs = std::max(e.bubbledMs, 5000.0f);
            spawnParticles(e.x, e.y, 0x6ef3ff, 6);
        }
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Sparkling, 5000.0f);
        StatusEffects::add(actor.state.statusEffects, StatusEffectId::Moonblessed, 5000.0f);
        g_audio.playSfx(SfxId::Unlock);
        broadcastItemFx(actor, id, actor.state.x, actor.state.y);
        showToast("Time Frozen for 5s!", 0x6ef3ff);
    } else if (id == "swap_orb") {
        ActiveEnemy* nearest = nullptr;
        float minD = 999999.0f;
        for (auto& e : g_game.enemies) {
            if (!e.alive || e.isBoss) continue;
            float d = dist2(actor.state.x, actor.state.y, e.x, e.y);
            if (d < minD) { minD = d; nearest = &e; }
        }
        if (nearest) {
            float ox = actor.state.x, oy = actor.state.y;
            actor.state.x = nearest->x; actor.state.y = nearest->y;
            nearest->x = ox; nearest->y = oy;
            actor.invulnMs = std::max(actor.invulnMs, 450.0f);
            damageEnemy(*nearest, 3.0f);
            g_audio.playSfx(SfxId::Pickup);
            broadcastItemFx(actor, id, ox, oy, true, actor.state.x, actor.state.y);
            showToast("Swapped & Shocked!", 0x6ef3ff);
        }
    } else if (id == "meteor_whistle") {
        g_audio.playSfx(SfxId::Pickup);
        showToast("Meteors incoming!", 0xff6b35);
        for (int m = 0; m < 3; ++m) {
            float mx = actor.state.x + static_cast<float>((std::rand() % 96) - 48);
            float my = actor.state.y + static_cast<float>((std::rand() % 96) - 48);
            for (const auto& e : g_game.enemies) { if (e.alive) { mx = e.x; my = e.y; break; } }
            mx = std::max(32.0f, std::min(static_cast<float>(g_game.roomWidthPx - 32), mx));
            my = std::max(32.0f, std::min(static_cast<float>(g_game.roomHeightPx - 32), my));
            g_audio.playSfx(SfxId::MeteorCrash);
            addCircleFx(mx, my, 8.0f, 30.0f, 0xff4500, 0xffe066, 320.0f);
            spawnFireParticles(mx, my, 6);
            for (auto& e : g_game.enemies) {
                if (e.alive && dist2(mx, my, e.x, e.y) <= 44.0f) damageEnemy(e, 6.0f);
            }
            broadcastItemFx(actor, id, mx, my);
        }
    }

    Inventory::consumeUse(actor.state.inventory, slotIdx, 1);
}

void handlePrimaryAttack(LocalPlayerActor& actor) {
    if (actor.attackCooldownMs > 0.0f || actor.dodgeMs > 0.0f) return;
    const auto& item = actor.state.inventory[actor.state.activeSlot];

    if (item.valid && item.category == ItemCategory::Consumable) {
        actor.attackCooldownMs = 250.0f;
        useConsumable(actor, actor.state.activeSlot);
        return;
    }

    if (item.valid && item.category == ItemCategory::Weapon) {
        const auto* w = Data::findWeapon(item.id);
        if (!w) return;
        if (w->style == WeaponStyle::BeamPrism || w->style == WeaponStyle::Flamethrower) return;
        if (w->staminaCost > 0) {
            if (actor.state.stamina < static_cast<float>(w->staminaCost)) {
                showToast("Not enough stamina!", 0xff5d8f);
                return;
            }
            actor.state.stamina -= static_cast<float>(w->staminaCost);
        }
        actor.attackCooldownMs = static_cast<float>(w->cooldownMs);
        spawnWeaponAttack(actor.state.x, actor.state.y, actor.state.aimAngle, w->id, actor.state.id, true);
        if (g_net.mode != Net::Mode::Solo) {
            Net::Json ev = Net::Json::object();
            ev.set("peerId", actor.state.id);
            ev.set("gx", g_game.currentRoom->gx); ev.set("gy", g_game.currentRoom->gy);
            ev.set("x", actor.state.x); ev.set("y", actor.state.y);
            ev.set("angle", actor.state.aimAngle);
            ev.set("weaponId", w->id);
            g_net.broadcastAttack(ev);
        }
        if (!Data::isMeleeStyle(w->style) && w->style != WeaponStyle::NecromancyStaff) {
            bool tutBow = (g_game.isTutorial && std::string(w->id) == "starstring_bow" && g_game.currentRoom->tutorialStep <= 3);
            if (!tutBow && Inventory::consumeUse(actor.state.inventory, actor.state.activeSlot, 1)) {
                g_audio.playSfx(SfxId::BreakItem);
                showToast(std::string(w->name) + " broke!", 0xffe066);
            }
        }
    } else {
        actor.attackCooldownMs = 300.0f;
        spawnWeaponAttack(actor.state.x, actor.state.y, actor.state.aimAngle, "unarmed", actor.state.id, true);
    }
}

void handleSecondaryAction(LocalPlayerActor& actor) {
    const auto& item = actor.state.inventory[actor.state.activeSlot];
    if (!item.valid || item.category != ItemCategory::Consumable) return;
    useConsumable(actor, actor.state.activeSlot);
}

void updateHeldWeapons(LocalPlayerActor& actor, float dt) {
    actor.beamActive = false;
    actor.flameActive = false;
    if (actor.state.downed || actor.dodgeMs > 0.0f || g_game.mapOpen || g_game.shopOpen || g_game.pauseOpen) {
        actor.beamDamageTickMs = 0.0f;
        actor.flameDamageTickMs = 0.0f;
        return;
    }

    const auto& item = actor.state.inventory[actor.state.activeSlot];
    if (!item.valid || item.category != ItemCategory::Weapon) return;
    const auto* w = Data::findWeapon(item.id);
    if (!w) return;

    PlayerInputSample inp = g_localCoopActive
        ? g_input.samplePlayer(actor.scheme, actor.deviceChannel)
        : g_input.sampleSoloPlayer();
    if (!inp.attackHeld) return;

    if (item.id == "aurora_harp" && actor.attackCooldownMs <= 0.0f) {
        handlePrimaryAttack(actor);
        return;
    }

    float cosA = std::cos(actor.state.aimAngle), sinA = std::sin(actor.state.aimAngle);
    float reach = w->range;
    for (float d = 8.0f; d <= w->range; d += 4.0f) {
        if (isPointSolid(actor.state.x + cosA * d, actor.state.y + sinA * d, false)) { reach = d; break; }
    }

    if (w->style == WeaponStyle::BeamPrism) {
        actor.beamActive = true;
        actor.beamEndX = actor.state.x + cosA * reach;
        actor.beamEndY = actor.state.y + sinA * reach;
        actor.beamDamageTickMs += dt;
        if (actor.beamDamageTickMs >= 160.0f) {
            actor.beamDamageTickMs -= 160.0f;
            for (auto& e : g_game.enemies) {
                if (!e.alive) continue;
                float dx = e.x - actor.state.x, dy = e.y - actor.state.y;
                float along = dx * cosA + dy * sinA;
                float perp = std::fabs(-sinA * dx + cosA * dy);
                if (along >= 0.0f && along <= reach + 12.0f && perp <= (e.isBoss ? 14.0f : 9.0f)) {
                    e.burningMs = 3000.0f;
                    damageEnemy(e, w->damage);
                }
            }
            for (auto& c : g_game.crates) {
                if (!c.alive) continue;
                float dx = c.x - actor.state.x, dy = c.y - actor.state.y;
                float along = dx * cosA + dy * sinA;
                float perp = std::fabs(-sinA * dx + cosA * dy);
                if (along >= 0.0f && along <= reach + 9.0f && perp <= 9.0f) smashCrate(c);
            }
        }
        actor.beamDrainAccumMs += dt;
        while (actor.beamDrainAccumMs >= 100.0f) {
            actor.beamDrainAccumMs -= 100.0f;
            if (Inventory::consumeUse(actor.state.inventory, actor.state.activeSlot, 1)) {
                g_audio.playSfx(SfxId::BreakItem);
                showToast(std::string(w->name) + " broke!", 0xffe066);
                break;
            }
        }
    } else if (w->style == WeaponStyle::Flamethrower) {
        actor.flameActive = true;
        actor.flameFxAccumMs += dt;
        if (actor.flameFxAccumMs >= 38.0f) {
            actor.flameFxAccumMs = 0.0f;
            spawnFireParticles(actor.state.x + cosA * 18.0f, actor.state.y + sinA * 18.0f, 2);
        }
        actor.flameDamageTickMs += dt;
        if (actor.flameDamageTickMs >= 250.0f) {
            actor.flameDamageTickMs -= 250.0f;
            for (auto& e : g_game.enemies) {
                if (!e.alive) continue;
                float dx = e.x - actor.state.x, dy = e.y - actor.state.y;
                float along = dx * cosA + dy * sinA;
                float perp = std::fabs(-sinA * dx + cosA * dy);
                float hw = (e.isBoss ? 18.0f : 13.0f) + (along / w->range) * 8.0f;
                if (along >= 0.0f && along <= reach + 12.0f && perp <= hw) {
                    e.burningMs = 3000.0f;
                    damageEnemy(e, w->damage);
                }
            }
        }
        actor.flameDrainAccumMs += dt;
        while (actor.flameDrainAccumMs >= 100.0f) {
            actor.flameDrainAccumMs -= 100.0f;
            if (Inventory::consumeUse(actor.state.inventory, actor.state.activeSlot, 1)) {
                g_audio.playSfx(SfxId::BreakItem);
                showToast(std::string(w->name) + " broke!", 0xffe066);
                break;
            }
        }
    }
}

namespace {

void spawnStarShatterShards(float x, float y, const std::string& ownerId, const std::string& excludeUid = "") {
    static const uint32_t pc[4] = { 0xffe066, 0xffd275, 0xffffff, 0xff9f1c };
    for (int i = 0; i < 12; ++i) {
        TransientFx fx;
        fx.kind = TransientFx::Kind::Particle;
        float a = (2.0f * PI_F * i) / 12.0f + static_cast<float>((std::rand() % 40) - 20) * 0.01f;
        float d = static_cast<float>(14 + std::rand() % 17);
        fx.x = x; fx.y = y;
        fx.vx = std::cos(a) * d / 0.3f; fx.vy = std::sin(a) * d / 0.3f;
        fx.color = pc[i % 4];
        fx.texKey = (i % 2 == 0) ? "particle_star" : "particle_spark";
        fx.lifeMs = fx.maxLifeMs = 300.0f;
        g_game.fxList.push_back(fx);
    }
    float baseA = static_cast<float>(std::rand() % 628) * 0.01f;
    for (int k = 0; k < 6; ++k) {
        float a = baseA + (2.0f * PI_F * k) / 6.0f + static_cast<float>((std::rand() % 30) - 15) * 0.01f;
        createPlayerProjectile(x, y, a, 175.0f, 1.0f, 0xffe066, false, false, 0, false, false, ownerId,
                               false, false, 340.0f);
        auto& sh = g_game.projectiles.back();
        sh.textureKey = "proj_shard";
        sh.color = (k % 2 == 0) ? 0xffe066 : 0xffd275;
        sh.scale = 0.75f;
        sh.rotateToVelocity = true;
        sh.rotation = a;
        if (!excludeUid.empty()) sh.hitUids.insert(excludeUid);
    }
}

void spawnMushroomSplitSpores(float x, float y, float bounceAngle, uint32_t color, const std::string& ownerId,
                              const std::string& excludeUid = "") {
    spawnParticles(x, y, color, 5);
    for (float off : { -0.28f, 0.0f, 0.28f }) {
        createPlayerProjectile(x, y, bounceAngle + off, 175.0f, 1.0f, color, false, false, 1, false, false, ownerId,
                               false, false, 900.0f);
        auto& ch = g_game.projectiles.back();
        ch.scale = 0.65f;
        if (!excludeUid.empty()) ch.hitUids.insert(excludeUid);
    }
}

void spawnEnemySporeBurst(float x, float y, float damage, uint32_t color) {
    spawnParticles(x, y, color, 5);
    float baseA = static_cast<float>(std::rand() % 628) * 0.01f;
    for (int k = 0; k < 3; ++k) {
        createEnemyProjectile(x, y, baseA + (2.0f * PI_F * k) / 3.0f, 95.0f, static_cast<int>(damage), color,
                              false, "", "proj_spore", 0.78f, 650.0f, 0, false, 0.25f);
    }
}

void spawnShockExplosion(float x, float y, const std::string& directHitUid) {
    addCircleFx(x, y, 8.0f, 38.0f, 0x6ef3ff, 0xffffff, 210.0f);
    spawnParticles(x, y, 0x6ef3ff, 7);
    for (auto& o : g_game.enemies) {
        if (!o.alive || o.uid == directHitUid) continue;
        if (dist2(x, y, o.x, o.y) <= 38.0f) {
            spawnParticles(o.x, o.y, 0x6ef3ff, 3);
            damageEnemy(o, 1.0f);
        }
    }
}

void spawnVoidUnderneath(float x, float y, float radius) {
    addCircleFx(x, y + 3.0f, radius * 0.15f, radius, 0x070412, 0xff47b6, 430.0f);
    addCircleFx(x, y + 3.0f, radius * 0.1f, radius * 0.65f, 0x3b0764, 0xc084fc, 430.0f);
    spawnParticles(x, y + 3.0f, 0xff47b6, 6);
}

void dropMissedSyringe(const ActiveProjectile& pr, float dx, float dy) {
    spawnParticles(dx, dy, 0x66ffd9, 4);
    if (pr.fromRemoteEvent) return;
    char uid[40]; std::snprintf(uid, sizeof(uid), "drop_%d", g_game.projSeq++);
    spawnRoomLoot(uid, LootSpawnState::Kind::Item, dx, dy, "syringe", 1, 1, true);
}

void blockEnemyShooter(const ActiveProjectile& pr) {
    if (pr.shooterUid.empty()) return;
    for (auto& e : g_game.enemies) {
        if (e.uid != pr.shooterUid || !e.alive || e.isBoss) continue;
        e.blockedShots++;
        if (e.blockedShots >= 2) {
            e.blockedShots = 0;
            e.repositionMs = 1600.0f;
            e.repositionDir = (std::rand() % 2) ? 1 : -1;
        }
        break;
    }
}

LocalPlayerActor* findLocalOwner(const std::string& ownerId) {
    for (auto& lp : g_game.localPlayers) if (lp.state.id == ownerId) return &lp;
    return nullptr;
}

} // namespace

void spawnSlimeSplatter(float x, float y, bool fromEnemy) {
    float sx = std::max(24.0f, std::min(std::max(24.0f, static_cast<float>(g_game.roomWidthPx) - 24.0f), x));
    float sy = std::max(24.0f, std::min(std::max(24.0f, static_cast<float>(g_game.roomHeightPx) - 24.0f), y));
    g_game.slimeSplatters.push_back({ sx, sy, fromEnemy ? 14.0f : 17.0f, fromEnemy ? 3400.0f : 5000.0f, fromEnemy });
}

void damageSkeleton(ActiveSkeleton& sk, float dmg) {
    if (!sk.alive) return;
    sk.hp -= dmg;
    sk.hitFlashMs = 140.0f;
    spawnParticles(sk.x, sk.y, 0xe2e8f0, 4);
    if (sk.hp <= 0.0f) {
        spawnParticles(sk.x, sk.y, 0xc084fc, 8);
        sk.alive = false;
    }
}

void updatePrismBeams(float dt) {
    for (int i = static_cast<int>(g_game.prismBeams.size()) - 1; i >= 0; --i) {
        auto& pb = g_game.prismBeams[i];

        // The beam is anchored to its owner
        float sx = pb.x, sy = pb.y;
        if (pb.isLocal) {
            LocalPlayerActor* owner = findLocalOwner(pb.ownerId);
            if (!owner) owner = &g_game.curActor();
            if (owner->state.downed) { g_game.prismBeams.erase(g_game.prismBeams.begin() + i); continue; }
            sx = owner->state.x; sy = owner->state.y;
        } else {
            auto it = g_game.remotePlayers.find(pb.ownerId);
            if (it == g_game.remotePlayers.end()) { g_game.prismBeams.erase(g_game.prismBeams.begin() + i); continue; }
            sx = it->second.displayX; sy = it->second.displayY;
        }
        pb.x = sx; pb.y = sy;

        float cosA = std::cos(pb.angle), sinA = std::sin(pb.angle);
        float ex = sx + cosA * pb.range, ey = sy + sinA * pb.range;
        float beamLen = pb.range;
        for (float d = 8.0f; d <= pb.range; d += 3.0f) {
            float px = sx + cosA * d, py = sy + sinA * d;
            if (isPointSolid(px, py, false)) { ex = px; ey = py; beamLen = d; break; }
        }
        pb.endX = ex; pb.endY = ey;

        if (pb.chargeMs > 0.0f) {
            pb.chargeMs -= dt;
            if (pb.chargeMs <= 0.0f) g_audio.playSfx(SfxId::LaserPowerup);
            continue;
        }
        pb.activeMs -= dt;
        if (pb.activeMs <= 0.0f) { g_game.prismBeams.erase(g_game.prismBeams.begin() + i); continue; }

        pb.fxAccumMs += dt;
        if (pb.fxAccumMs >= 95.0f) { pb.fxAccumMs = 0.0f; spawnParticles(ex, ey, 0xffffff, 2); }

        if (pb.isLocal) {
            for (auto& e : g_game.enemies) {
                if (!e.alive || pb.hitUids.count(e.uid)) continue;
                float dx = e.x - sx, dy = e.y - sy;
                float along = dx * cosA + dy * sinA;
                float pad = e.isBoss ? 14.0f : 9.0f;
                if (along < 0.0f || along > beamLen + pad) continue;
                float perp = std::fabs(-sinA * dx + cosA * dy);
                if (perp <= pad) {
                    pb.hitUids.insert(e.uid);
                    damageEnemy(e, pb.damage);
                }
            }
            for (auto& c : g_game.crates) {
                if (!c.alive) continue;
                float dx = c.x - sx, dy = c.y - sy;
                float along = dx * cosA + dy * sinA;
                if (along < 0.0f || along > beamLen + 9.0f) continue;
                if (std::fabs(-sinA * dx + cosA * dy) <= 9.0f) smashCrate(c);
            }
        }
    }
}

void updateProjectiles(float dt) {
    float sec = dt / 1000.0f;
    float frames = dt / 16.67f;
    constexpr float DEG = PI_F / 180.0f;
    g_game.projectiles.reserve(g_game.projectiles.size() + 128); // spawned shards/spores must not invalidate references

    for (int i = static_cast<int>(g_game.projectiles.size()) - 1; i >= 0; --i) {
        if (i >= static_cast<int>(g_game.projectiles.size())) continue;
        auto& pr = g_game.projectiles[i];
        if (!pr.alive) { g_game.projectiles.erase(g_game.projectiles.begin() + i); continue; }

        if (pr.netSynced) {
            pr.lifeMs -= dt;
            if (pr.lifeMs <= 0.0f) { pr.alive = false; continue; }
            float lerp = 1.0f - std::exp(-dt * 0.02f);
            pr.x += (pr.targetX - pr.x) * lerp + pr.vx * sec * 0.35f;
            pr.y += (pr.targetY - pr.y) * lerp + pr.vy * sec * 0.35f;
            if (pr.spinSpeed != 0.0f) pr.rotation += pr.spinSpeed * dt * DEG;
            continue;
        }

        pr.lifeMs -= dt;
        if (pr.lifeMs <= 0.0f) {
            if (pr.starBomb) triggerStarBomb(pr.x, pr.y, pr.fromRemoteEvent);
            else if (pr.sporeBurst) spawnEnemySporeBurst(pr.x, pr.y, pr.damage, pr.color);
            else if (pr.slimeSplatter && !pr.fromPlayer) spawnSlimeSplatter(pr.x, pr.y, true);
            else if (pr.bubbled) spawnParticles(pr.x, pr.y, 0x6ef3ff, 4);
            else if (pr.healsAlly && pr.fromPlayer) dropMissedSyringe(pr, pr.x, pr.y);
            pr.alive = false;
            continue;
        }
        if (pr.bubbled) continue;

        if (pr.homing && !pr.fromPlayer) {
            LocalPlayerActor* t = nullptr;
            float bd = 1e9f;
            for (auto& lp : g_game.localPlayers) {
                if (lp.state.downed) continue;
                float d = dist2(pr.x, pr.y, lp.state.x, lp.state.y);
                if (d < bd) { bd = d; t = &lp; }
            }
            if (t) {
                float curSpd = std::hypot(pr.vx, pr.vy);
                if (curSpd < 1.0f) curSpd = 95.0f;
                float ta = std::atan2(t->state.y - pr.y, t->state.x - pr.x);
                float k = 1.0f - std::pow(1.0f - 0.035f, frames);
                pr.vx += (std::cos(ta) * curSpd - pr.vx) * k;
                pr.vy += (std::sin(ta) * curSpd - pr.vy) * k;
            }
        }

        if (pr.accel != 0.0f) {
            float curSpd = std::hypot(pr.vx, pr.vy);
            if (curSpd > 0.0f && curSpd < 175.0f) {
                float f = (curSpd + pr.accel * sec) / curSpd;
                pr.vx *= f; pr.vy *= f;
            }
        }
        if (pr.curveRate != 0.0f) {
            float rot = pr.curveRate * sec;
            float c = std::cos(rot), s = std::sin(rot);
            float nvx = pr.vx * c - pr.vy * s, nvy = pr.vx * s + pr.vy * c;
            pr.vx = nvx; pr.vy = nvy;
        }
        if (pr.wobbleAmp != 0.0f) {
            pr.wobblePhase += dt * (pr.wobbleFreq != 0.0f ? pr.wobbleFreq : 0.012f);
            float spd = std::max(1.0f, std::hypot(pr.vx, pr.vy));
            float off = std::cos(pr.wobblePhase) * pr.wobbleAmp * frames;
            pr.x += (-pr.vy / spd) * off;
            pr.y += (pr.vx / spd) * off;
        }

        if (pr.spinSpeed != 0.0f) pr.rotation += pr.spinSpeed * dt * DEG;
        else if (pr.rotateToVelocity && (pr.vx != 0.0f || pr.vy != 0.0f)) pr.rotation = std::atan2(pr.vy, pr.vx);

        if (pr.homing && pr.fromPlayer && !g_game.enemies.empty()) {
            ActiveEnemy* best = nullptr;
            float bd = 1e9f;
            for (auto& e : g_game.enemies) {
                if (!e.alive) continue;
                float d = dist2(pr.x, pr.y, e.x, e.y);
                if (d < bd) { bd = d; best = &e; }
            }
            if (best) {
                float ta = std::atan2(best->y - pr.y, best->x - pr.x);
                float hs = pr.shockBlast ? 240.0f : 145.0f;
                float k = 1.0f - std::pow(1.0f - 0.08f, frames);
                pr.vx += (std::cos(ta) * hs - pr.vx) * k;
                pr.vy += (std::sin(ta) * hs - pr.vy) * k;
            }
        }

        if (pr.boomerang || pr.starShatter || pr.starBomb) pr.rotation += dt * (pr.boomerang ? 1.1f : 0.6f) * DEG;
        if (pr.lunarDisc) {
            pr.lunarSliceMs += dt;
            if (pr.lunarSliceMs >= 200.0f) { pr.lunarSliceMs = 0.0f; pr.hitUids.clear(); }
        }
        if (pr.isMusicNote) {
            pr.floatPhase += dt * 0.014f;
            pr.y += std::cos(pr.floatPhase) * 0.45f * frames;
        }

        if (pr.boomerang && !pr.returning && pr.lifeMs < 600.0f) {
            pr.returning = true;
            pr.hitUids.clear();
        }
        if (pr.boomerang && pr.returning) {
            LocalPlayerActor* owner = findLocalOwner(pr.ownerId);
            float ox, oy;
            if (owner) { ox = owner->state.x; oy = owner->state.y; }
            else {
                auto it = g_game.remotePlayers.find(pr.ownerId);
                if (it != g_game.remotePlayers.end()) { ox = it->second.displayX; oy = it->second.displayY; }
                else { ox = g_game.curPlayer().x; oy = g_game.curPlayer().y; }
            }
            if (dist2(pr.x, pr.y, ox, oy) < 14.0f) { pr.alive = false; continue; }
            float ra = std::atan2(oy - pr.y, ox - pr.x);
            pr.vx = std::cos(ra) * 300.0f;
            pr.vy = std::sin(ra) * 300.0f;
        }

        float nx = pr.x + pr.vx * sec;
        float ny = pr.y + pr.vy * sec;

        // Wall bounce or impact
        if (!(pr.boomerang && pr.returning) && isPointSolid(nx, ny, false)) {
            bool hitX = isPointSolid(nx, pr.y, false);
            bool hitY = isPointSolid(pr.x, ny, false);
            if (!hitX && !hitY) { hitX = hitY = true; }
            float rvx = hitX ? -pr.vx : pr.vx;
            float rvy = hitY ? -pr.vy : pr.vy;
            if (pr.splitSpore) {
                spawnMushroomSplitSpores(pr.x, pr.y, std::atan2(rvy, rvx), pr.color, pr.ownerId);
                pr.alive = false;
                continue;
            }
            if (pr.bouncesLeft > 0) {
                pr.bouncesLeft--;
                pr.vx = rvx; pr.vy = rvy;
                nx = pr.x + pr.vx * sec;
                ny = pr.y + pr.vy * sec;
                if (isPointSolid(nx, ny, false)) { nx = pr.x; ny = pr.y; }
            } else {
                float spd = std::max(1.0f, std::hypot(pr.vx, pr.vy));
                if (pr.starBomb) triggerStarBomb(pr.x, pr.y, pr.fromRemoteEvent);
                else if (pr.starShatter) spawnStarShatterShards(pr.x - pr.vx / spd * 4.0f, pr.y - pr.vy / spd * 4.0f, pr.ownerId);
                else if (pr.sporeBurst) spawnEnemySporeBurst(pr.x, pr.y, pr.damage, pr.color);
                else if (pr.healsAlly) dropMissedSyringe(pr, pr.x - pr.vx / spd * 6.0f, pr.y - pr.vy / spd * 6.0f);
                else {
                    if (pr.slimeSplatter) spawnSlimeSplatter(pr.x, pr.y, !pr.fromPlayer);
                    spawnParticles(pr.x, pr.y, pr.color, 3);
                }
                if (!pr.fromPlayer) blockEnemyShooter(pr);
                pr.alive = false;
                continue;
            }
        }
        pr.x = nx; pr.y = ny;

        if (pr.fromPlayer) {
            // Crate collision
            bool consumed = false;
            for (auto& c : g_game.crates) {
                if (c.alive && dist2(pr.x, pr.y, c.x, c.y) < 12.0f) {
                    if (!pr.fromRemoteEvent && !pr.slimeSplatter) smashCrate(c);
                    if (pr.starBomb) triggerStarBomb(pr.x, pr.y, pr.fromRemoteEvent);
                    if (!pr.boomerang) { pr.alive = false; consumed = true; }
                    break;
                }
            }
            if (consumed) continue;

            // Syringe heals allies
            if (pr.healsAlly) {
                bool healed = false;
                for (auto& lp : g_game.localPlayers) {
                    if (lp.state.id == pr.ownerId || lp.state.downed) continue;
                    if (dist2(pr.x, pr.y, lp.state.x, lp.state.y) < 14.0f) {
                        lp.state.hp = std::min(lp.state.maxHp, lp.state.hp + pr.healAmount);
                        g_audio.playSfx(SfxId::Heal);
                        spawnParticles(lp.state.x, lp.state.y, 0x66ffd9, 10);
                        showToast("Healed " + lp.state.name + " (+" + std::to_string(pr.healAmount) + " HP)!", 0x66ffd9);
                        healed = true;
                        break;
                    }
                }
                if (!healed && !g_localCoopActive && g_net.mode != Net::Mode::Solo && g_game.currentRoom &&
                    pr.ownerId == g_game.localPlayers[0].state.id) {
                    for (const auto& kv : g_game.remotePlayers) {
                        const auto& al = kv.second.snap;
                        if (al.downed || al.gx != g_game.currentRoom->gx || al.gy != g_game.currentRoom->gy) continue;
                        if (dist2(pr.x, pr.y, al.x, al.y) < 14.0f) {
                            Net::Json ev = Net::Json::object();
                            ev.set("peerId", pr.ownerId);
                            ev.set("gx", g_game.currentRoom->gx); ev.set("gy", g_game.currentRoom->gy);
                            ev.set("kind", "heal"); ev.set("targetId", kv.first); ev.set("amount", pr.healAmount);
                            g_net.broadcastInteract(ev);
                            g_audio.playSfx(SfxId::Heal);
                            spawnParticles(al.x, al.y, 0x66ffd9, 10);
                            showToast("Healed " + al.name + " (+" + std::to_string(pr.healAmount) + " HP)!", 0x66ffd9);
                            healed = true;
                            break;
                        }
                    }
                }
                if (healed) pr.alive = false;
                continue;
            }

            if (pr.fromRemoteEvent) continue;

            // Crystal Guardian shield orbs reflect shots
            bool reflected = false;
            if (!pr.boomerang) {
                for (auto& e : g_game.enemies) {
                    if (!e.alive) continue;
                    float ox[3], oy[3], oa[3];
                    int n = getCrystalShieldOrbs(e, ox, oy, oa);
                    for (int k = 0; k < n; ++k) {
                        if (dist2(pr.x, pr.y, ox[k], oy[k]) >= 9.0f) continue;
                        float na = std::atan2(oy[k] - e.y, ox[k] - e.x);
                        float nvx = std::cos(na), nvy = std::sin(na);
                        float dot = pr.vx * nvx + pr.vy * nvy;
                        if (dot < 0.0f) { pr.vx -= 2.0f * dot * nvx; pr.vy -= 2.0f * dot * nvy; }
                        else { pr.vx = -pr.vx; pr.vy = -pr.vy; }
                        pr.fromPlayer = false;
                        pr.ownerId = "enemy";
                        pr.damage = 1.0f;
                        pr.color = 0x6ef3ff;
                        pr.lifeMs = std::max(pr.lifeMs, 1800.0f);
                        pr.hitUids.clear();
                        pr.x = ox[k] + nvx * 10.0f; pr.y = oy[k] + nvy * 10.0f;
                        g_audio.playSfx(SfxId::Hit);
                        spawnParticles(ox[k], oy[k], 0x6ef3ff, 5);
                        reflected = true;
                        break;
                    }
                    if (reflected) break;
                }
            }
            if (reflected) continue;

            // Bubbles trap enemy bullets
            if (pr.bubbles) {
                bool trapped = false;
                for (auto& ep : g_game.projectiles) {
                    if (ep.fromPlayer || !ep.alive || ep.bubbled) continue;
                    if (dist2(pr.x, pr.y, ep.x, ep.y) < 12.0f) {
                        ep.bubbled = true;
                        ep.vx = ep.vy = 0.0f;
                        ep.lifeMs = 2000.0f;
                        spawnParticles(ep.x, ep.y, 0x6ef3ff, 4);
                        trapped = true;
                        break;
                    }
                }
                if (trapped) { pr.alive = false; continue; }
            }

            // Enemy hit
            bool gone = false;
            for (auto& e : g_game.enemies) {
                if (!e.alive || pr.hitUids.count(e.uid)) continue;
                if (dist2(pr.x, pr.y, e.x, e.y) >= (e.isBoss ? 18.0f : 11.0f)) continue;
                pr.hitUids.insert(e.uid);
                if (pr.textureKey == "proj_arrow") g_audio.playSfx(SfxId::ArrowHit);
                if (pr.slows) e.slowedMs = 3000.0f;
                if (pr.freezes) {
                    if (e.isBoss) e.frostSlowMs = 2500.0f;
                    else { e.frozenMs = 1000.0f; e.iceHits = 0; }
                }
                if (pr.bubbles && !e.isBoss) {
                    e.bubbledMs = 1500.0f;
                    float pa = std::atan2(pr.vy, pr.vx);
                    e.bubbleDriftVx = std::cos(pa) * 14.0f;
                    e.bubbleDriftVy = std::sin(pa) * 14.0f;
                }
                if (pr.burns) {
                    e.burningMs = 3000.0f; e.burnTickMs = 0.0f;
                    spawnParticles(e.x, e.y, 0xff6b35, 5);
                }
                if (pr.slimeSplatter) spawnSlimeSplatter(e.x, e.y, false);
                float dmg = pr.damage;
                if (pr.cometBoost) dmg += std::floor(dist2(pr.startX, pr.startY, pr.x, pr.y) / 45.0f);
                float hx = pr.x, hy = pr.y;
                std::string uid = e.uid;
                float ex = e.x, ey = e.y;
                bool boss = e.isBoss;
                if (pr.starBomb) triggerStarBomb(hx, hy);
                else damageEnemy(e, dmg);
                if (pr.starShatter) spawnStarShatterShards(hx, hy, pr.ownerId, uid);
                if (pr.voidRift) spawnVoidUnderneath(ex, ey, boss ? 22.0f : 15.0f);
                if (pr.shockBlast) spawnShockExplosion(hx, hy, uid);
                if (pr.splitSpore) {
                    float nx2 = hx - ex, ny2 = hy - ey;
                    float nl = std::max(0.001f, std::hypot(nx2, ny2));
                    float ux = nx2 / nl, uy = ny2 / nl;
                    float dot = pr.vx * ux + pr.vy * uy;
                    float rvx = dot < 0.0f ? pr.vx - 2.0f * dot * ux : -pr.vx;
                    float rvy = dot < 0.0f ? pr.vy - 2.0f * dot * uy : -pr.vy;
                    spawnMushroomSplitSpores(hx, hy, std::atan2(rvy, rvx), pr.color, pr.ownerId, uid);
                }
                if (!pr.boomerang) { pr.alive = false; gone = true; }
                break;
            }
            if (gone) continue;
            if (pr.alive && hitNyarlathotepArm(pr.x, pr.y, 10.0f, pr.damage) && !pr.boomerang) pr.alive = false;
        } else {
            if (pr.bubbled) continue;
            bool done = false;
            for (auto& lp : g_game.localPlayers) {
                if (lp.state.downed) continue;
                float d = dist2(pr.x, pr.y, lp.state.x, lp.state.y);
                if (StatusEffects::has(lp.state.statusEffects, StatusEffectId::Starward) && d < 15.0f) {
                    pr.fromPlayer = true;
                    pr.ownerId = lp.state.id;
                    pr.vx *= -1.45f; pr.vy *= -1.45f;
                    pr.lifeMs = 1400.0f;
                    pr.hitUids.clear();
                    pr.color = 0x6ef3ff;
                    g_audio.playSfx(SfxId::Swing);
                    spawnParticles(pr.x, pr.y, 0x6ef3ff, 4);
                    done = true;
                    break;
                }
                if (lp.dodgeMs > 0.0f && d < 10.0f) {
                    pr.alive = false;
                    break;
                }
                if (d < 10.0f) {
                    for (auto& e : g_game.enemies) if (e.uid == pr.shooterUid) e.blockedShots = 0;
                    if (pr.burns) StatusEffects::add(lp.state.statusEffects, StatusEffectId::Burning, 3000.0f);
                    if (pr.hasInflictEffect) StatusEffects::add(lp.state.statusEffects, pr.inflictEffect, pr.inflictDurationMs > 0.0f ? pr.inflictDurationMs : 2500.0f);
                    if (pr.slimeSplatter) spawnSlimeSplatter(pr.x, pr.y, true);
                    if (pr.sporeBurst) spawnEnemySporeBurst(pr.x, pr.y, pr.damage, pr.color);
                    damagePlayer(lp, static_cast<int>(pr.damage));
                    pr.alive = false;
                    done = true;
                    break;
                }
            }
            if (done) continue;
            for (auto& sk : g_game.skeletons) {
                if (!sk.alive || dist2(pr.x, pr.y, sk.x, sk.y) >= 9.0f) continue;
                damageSkeleton(sk, pr.damage);
                pr.alive = false;
                break;
            }
        }
    }
}

void updateGrapples(float dt) {
    for (auto& a : g_game.localPlayers) {
        if (a.grappleMs <= 0.0f) continue;
        a.grappleMs -= dt;
        float t = 1.0f - std::max(0.0f, a.grappleMs) / 110.0f;
        float e = 1.0f - (1.0f - t) * (1.0f - t);
        a.state.x = a.grappleFromX + (a.grappleToX - a.grappleFromX) * e;
        a.state.y = a.grappleFromY + (a.grappleToY - a.grappleFromY) * e;
        if (a.grappleMs > 0.0f) continue;
        a.state.x = a.grappleToX; a.state.y = a.grappleToY;
        g_audio.setGrappleReelActive(false);
        ActiveEnemy* direct = nullptr;
        if (!a.grappleTargetUid.empty())
            for (auto& e2 : g_game.enemies) if (e2.alive && e2.uid == a.grappleTargetUid) { direct = &e2; break; }
        if (direct) {
            g_audio.playSfx(SfxId::HeavySlam);
            float bx = direct->x, by = direct->y;
            damageEnemy(*direct, 2.0f, true, a.grappleAngle);
            for (auto& e2 : g_game.enemies) {
                if (&e2 == direct || !e2.alive) continue;
                float d = dist2(bx, by, e2.x, e2.y);
                if (d <= 26.0f) damageEnemy(e2, 2.0f, true, d > 2.0f ? std::atan2(e2.y - by, e2.x - bx) : a.grappleAngle);
            }
        } else if (a.grappleTargetUid.empty() && a.grappleWallHit) {
            bool slammed = false;
            for (auto& e2 : g_game.enemies) {
                if (!e2.alive) continue;
                float d = dist2(a.grappleHookX, a.grappleHookY, e2.x, e2.y);
                if (d <= 28.0f) {
                    damageEnemy(e2, 2.0f, true, d > 2.0f ? std::atan2(e2.y - a.grappleHookY, e2.x - a.grappleHookX) : a.grappleAngle);
                    slammed = true;
                }
            }
            if (slammed) { g_audio.playSfx(SfxId::HeavySlam); spawnParticles(a.state.x, a.state.y, 0xcbd5e1, 6); }
        }
    }
}

void updateSummonedSkeletons(float dt) {
    float sec = dt / 1000.0f;
    g_game.skeletons.erase(std::remove_if(g_game.skeletons.begin(), g_game.skeletons.end(),
                                          [](const ActiveSkeleton& s) { return !s.alive; }), g_game.skeletons.end());
    for (auto& sk : g_game.skeletons) {
        sk.hitFlashMs = std::max(0.0f, sk.hitFlashMs - dt);
        sk.attackCooldownMs = std::max(0.0f, sk.attackCooldownMs - dt);

        LocalPlayerActor* owner = findLocalOwner(sk.ownerId);
        if (!owner) owner = &g_game.curActor();
        if (owner->state.downed) continue;

        ActiveEnemy* tgt = nullptr;
        float bd = 1e9f;
        for (auto& e : g_game.enemies) {
            if (!e.alive) continue;
            float d = dist2(sk.x, sk.y, e.x, e.y);
            if (d < bd) { bd = d; tgt = &e; }
        }

        float mvx = 0.0f, mvy = 0.0f;
        float formA = (static_cast<float>(sk.formationIndex) * PI_F) / 2.0f;
        if (tgt) {
            float dx = std::max(22.0f, std::min(std::max(22.0f, static_cast<float>(g_game.roomWidthPx) - 22.0f), tgt->x + std::cos(formA) * 11.0f));
            float dy = std::max(22.0f, std::min(std::max(22.0f, static_cast<float>(g_game.roomHeightPx) - 22.0f), tgt->y + std::sin(formA) * 11.0f));
            float wd = dist2(sk.x, sk.y, dx, dy);
            float ma = std::atan2(dy - sk.y, dx - sk.x);
            float aa = std::atan2(tgt->y - sk.y, tgt->x - sk.x);
            sk.flipX = std::cos(aa) < 0.0f;
            if (bd > 12.0f && wd > 2.0f) { mvx = std::cos(ma) * 72.0f; mvy = std::sin(ma) * 72.0f; }
            if (bd <= (tgt->isBoss ? 22.0f : 17.0f) && sk.attackCooldownMs <= 0.0f) {
                sk.attackCooldownMs = 650.0f;
                damageEnemy(*tgt, 2.0f, true, aa);
                spawnParticles(tgt->x, tgt->y, 0xc084fc, 3);
            }
        } else {
            float tx = std::max(22.0f, std::min(std::max(22.0f, static_cast<float>(g_game.roomWidthPx) - 22.0f), owner->state.x + std::cos(formA) * 18.0f));
            float ty = std::max(22.0f, std::min(std::max(22.0f, static_cast<float>(g_game.roomHeightPx) - 22.0f), owner->state.y + std::sin(formA) * 18.0f));
            float d = dist2(sk.x, sk.y, tx, ty);
            if (d > 6.0f) {
                float a = std::atan2(ty - sk.y, tx - sk.x);
                sk.flipX = std::cos(a) < 0.0f;
                float spd = std::min(86.0f, 38.0f + d * 1.4f);
                mvx = std::cos(a) * spd; mvy = std::sin(a) * spd;
            }
        }

        for (const auto& other : g_game.skeletons) {
            if (&other == &sk || !other.alive) continue;
            float dx = sk.x - other.x, dy = sk.y - other.y;
            float d = std::hypot(dx, dy);
            if (d < 14.0f) {
                float pa = d > 0.01f ? std::atan2(dy, dx) : formA;
                float strength = ((14.0f - d) / 14.0f) * 58.0f;
                mvx += std::cos(pa) * strength; mvy += std::sin(pa) * strength;
            }
        }

        sk.x += mvx * sec;
        sk.y += mvy * sec;
        resolveCircleWalls(sk.x, sk.y, 5.0f, true);
    }
}

void updateCometTrail(float dt) {
    for (int i = static_cast<int>(g_game.cometNodes.size()) - 1; i >= 0; --i) {
        auto& cn = g_game.cometNodes[i];
        cn.lifeMs -= dt;
        if (cn.lifeMs <= 0.0f) { g_game.cometNodes.erase(g_game.cometNodes.begin() + i); continue; }
        for (auto& e : g_game.enemies) {
            if (e.alive && !cn.hitUids.count(e.uid) && dist2(cn.x, cn.y, e.x, e.y) <= (e.isBoss ? 18.0f : 13.0f)) {
                cn.hitUids.insert(e.uid);
                spawnParticles(e.x, e.y, 0xffe066, 3);
                damageEnemy(e, 2.0f);
            }
        }
    }
}

void updateSlimeSplatters(float dt) {
    for (int i = static_cast<int>(g_game.slimeSplatters.size()) - 1; i >= 0; --i) {
        auto& sp = g_game.slimeSplatters[i];
        sp.lifeMs -= dt;
        if (sp.lifeMs <= 0.0f) { g_game.slimeSplatters.erase(g_game.slimeSplatters.begin() + i); continue; }
        if (sp.fromEnemy) {
            for (auto& lp : g_game.localPlayers) {
                if (!lp.state.downed && dist2(sp.x, sp.y, lp.state.x, lp.state.y) < sp.radius) {
                    StatusEffects::add(lp.state.statusEffects, StatusEffectId::Sluggish, 800.0f);
                }
            }
        } else {
            for (auto& e : g_game.enemies) {
                if (e.alive && dist2(sp.x, sp.y, e.x, e.y) < sp.radius) {
                    e.slowedMs = std::max(e.slowedMs, 600.0f);
                }
            }
        }
    }
}

void updateFxList(float dt) {
    float sec = dt / 1000.0f;
    for (int i = static_cast<int>(g_game.fxList.size()) - 1; i >= 0; --i) {
        auto& fx = g_game.fxList[i];
        fx.lifeMs -= dt;
        if (fx.kind == TransientFx::Kind::Particle) {
            fx.x += fx.vx * sec;
            fx.y += fx.vy * sec;
        }
        if (fx.lifeMs <= 0.0f) {
            if (fx.kind == TransientFx::Kind::Decoy) triggerStarBomb(fx.x, fx.y, fx.visualOnlyBomb);
            g_game.fxList.erase(g_game.fxList.begin() + i);
        }
    }
}

bool replayRemoteItemFx(const Net::Json& ev, const std::string& ownerId) {
    std::string wid = ev.get("weaponId").asString("");
    float x = static_cast<float>(ev.get("x").asNumber(88.0));
    float y = static_cast<float>(ev.get("y").asNumber(88.0));
    if (wid == "heartdew_potion" || wid == "fairy_dust" || wid == "moonmilk" || wid == "starlight_brew" ||
        wid == "starlight_flask" || wid == "everheart_elixir" || wid == "titan_shroom" ||
        wid == "lucky_backpack" || wid == "gravity_jar" || wid == "chrono_hourglass") {
        g_audio.playSfx(SfxId::Heal);
        spawnParticles(x, y, 0x66ffd9, 10);
        return true;
    }
    if (wid == "blink_scroll" || wid == "swap_orb") {
        g_audio.playSfx(SfxId::Pickup);
        spawnParticles(x, y, 0xc084fc, 10);
        if (ev.has("tx")) spawnParticles(static_cast<float>(ev.get("tx").asNumber(x)), static_cast<float>(ev.get("ty").asNumber(y)), 0x6ef3ff, 10);
        return true;
    }
    if (wid == "grappling_hook") {
        g_audio.playSfx(SfxId::GrappleHit);
        return true;
    }
    if (wid == "meteor_whistle") {
        g_audio.playSfx(SfxId::MeteorCrash);
        addCircleFx(x, y, 8.0f, 30.0f, 0xff4500, 0xffe066, 320.0f);
        spawnFireParticles(x, y, 6);
        return true;
    }
    if (wid == "decoy_plush") {
        TransientFx dfx; dfx.kind = TransientFx::Kind::Decoy; dfx.x = x; dfx.y = y;
        dfx.lifeMs = 2600.0f; dfx.maxLifeMs = 2600.0f; dfx.visualOnlyBomb = true;
        g_game.fxList.push_back(dfx);
        return true;
    }
    if (wid == "chaos_dice") {
        int roll = static_cast<int>(ev.get("roll").asInt(0));
        if (roll == 3 && ev.has("tx")) {
            float tx = static_cast<float>(ev.get("tx").asNumber(x));
            float ty = static_cast<float>(ev.get("ty").asNumber(y));
            addLightningFx(tx, std::max(0.0f, ty - 90.0f), tx, ty);
            g_audio.playSfx(SfxId::Explosion);
        } else {
            g_audio.playSfx(SfxId::Heal);
            spawnParticles(x, y, 0xffe066, 10);
        }
        return true;
    }
    (void)ownerId;
    return false;
}

} // namespace GameSceneMod
