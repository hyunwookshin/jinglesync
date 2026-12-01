
#include <Arduino.h>
#include <driver/i2s.h>
#include <arduinoFFT.h>
#include <math.h>
#include <string.h>

// ============================================================
// JingleSync - Accumulating-evidence rhythm tracker
// ============================================================

// Microphone
constexpr int I2S_SCK = 26;
constexpr int I2S_WS  = 25;
constexpr int I2S_SD  = 33;

constexpr i2s_port_t I2S_PORT = I2S_NUM_0;

constexpr int SAMPLE_RATE = 16000;
constexpr int FFT_SIZE = 512;
constexpr int HOP_SIZE = 256;

// Onset detection (unchanged)
constexpr float SENSITIVITY = 2.5f;
constexpr float MIN_FLUX = 0.18f;
constexpr float MIN_RMS = 20000.0f;
constexpr float ADAPTATION = 0.03f;

constexpr unsigned long MIN_BEAT_INTERVAL_MS = 60;

constexpr int FIRST_BIN = 4;
constexpr int LAST_BIN = 192;

// Lighting output: active-HIGH AOD4184 module on GPIO27.
constexpr int MOSFET_PIN = 27;
constexpr unsigned long LIGHT_PULSE_MS = 110;
constexpr unsigned long IDLE_ON_MS = 1500;
constexpr unsigned long IDLE_OFF_MS = 1500;
constexpr unsigned long IDLE_AFTER_SILENCE_MS = 3000;
constexpr unsigned long MIN_FLASH_SPACING_MS = 90;

bool lightOn = false;
unsigned long lightOffAt = 0;
unsigned long lastFlashAt = 0;
bool idleMode = false;
unsigned long idleTransitionAt = 0;

// Called frequently, including when I2S reads fail. millis()-based comparisons
// avoid blocking the audio-processing loop with delay().
void serviceLights(unsigned long now) {
    if (!idleMode && lightOn && (int32_t)(now - lightOffAt) >= 0) {
        digitalWrite(MOSFET_PIN, LOW);
        lightOn = false;
    }
}

void flashLights(unsigned long now) {
    // A musical beat immediately overrides a long idle illumination.
    idleMode = false;
    if (lastFlashAt != 0 &&
        now - lastFlashAt < MIN_FLASH_SPACING_MS) {
        return;
    }
    digitalWrite(MOSFET_PIN, HIGH);
    lightOn = true;
    lightOffAt = now + LIGHT_PULSE_MS;
    lastFlashAt = now;
}


// Rhythm estimation
constexpr int MAX_ONSETS = 128;
constexpr unsigned long RHYTHM_WINDOW_MS = 8000;
constexpr unsigned long RHYTHM_REPORT_MS = 1000;

constexpr int MIN_BPM = 70;
constexpr int MAX_BPM = 180;

constexpr int MIN_ONSETS_FOR_RHYTHM = 8;
constexpr int MIN_SUPPORTED_BEATS = 4;

constexpr float BEAT_TOLERANCE_MS = 60.0f;
constexpr int PHASE_STEPS = 16;

// Tracking
constexpr float HOLD_CONFIDENCE = 0.45f;

constexpr unsigned long SILENCE_GRACE_MS = 3000;
constexpr unsigned long MAX_HOLD_MS = 6000;

constexpr float SWITCH_SCORE_MARGIN = 0.08f;
constexpr int SWITCH_REPORTS = 4;

constexpr float TEMPO_SMOOTHING = 0.20f;
constexpr float PHASE_SMOOTHING = 0.15f;
constexpr float MAX_PHASE_CORRECTION_MS = 20.0f;
constexpr float TEMPO_NEAR_RANGE = 12.0f;

constexpr unsigned long TEMPO_MEMORY_MS = 15000;

// ============================================================
// NEW: Acquisition evidence
// ============================================================

constexpr float ACQUIRE_TARGET = 4.0f;
constexpr float ACQUIRE_MIN_CONFIDENCE = 0.50f;
constexpr float ACQUIRE_STRONG_CONFIDENCE = 0.65f;

constexpr float ACQUIRE_TEMPO_TOLERANCE = 8.0f;

constexpr float ACQUIRE_WEAK_DECAY = 0.30f;
constexpr float ACQUIRE_MISSING_DECAY = 0.45f;
constexpr float ACQUIRE_TEMPO_CHANGE_DECAY = 1.50f;

// At least two distinct rhythm reports must support
// a candidate before synchronization is allowed.
constexpr int MIN_ACQUIRE_REPORTS = 2;

float acquireEvidence = 0.0f;
float acquireBpm = 0.0f;
int acquireReports = 0;
unsigned long acquireStartTime = 0;

// ============================================================
// Audio buffers
// ============================================================

int32_t samples[HOP_SIZE];

float audioWindow[FFT_SIZE] = {};
float vReal[FFT_SIZE];
float vImag[FFT_SIZE];
float hannWindow[FFT_SIZE];

float previousSpectrum[FFT_SIZE / 2] = {};

ArduinoFFT<float> FFT(
    vReal,
    vImag,
    FFT_SIZE,
    SAMPLE_RATE
);

float averageFlux = 0;
float fluxDeviation = 0;

float previousFlux = 0;
float olderFlux = 0;
float previousThreshold = 0;
float previousRms = 0;

unsigned long lastBeatTime = 0;
int frameCount = 0;

// ============================================================
// Onset history
// ============================================================

unsigned long onsetTimes[MAX_ONSETS] = {};
int onsetCount = 0;

unsigned long lastOnsetTime = 0;

// Idle only after sustained absence of detected onsets. When the tracker is
// searching but music is present, flashes come from individual onsets instead.
void serviceIdleFlashes(unsigned long now) {
    bool silent = lastOnsetTime == 0 ||
        now - lastOnsetTime >= IDLE_AFTER_SILENCE_MS;

    if (!silent) {
        if (idleMode) {
            idleMode = false;
            digitalWrite(MOSFET_PIN, LOW);
            lightOn = false;
        }
        return;
    }

    if (!idleMode) {
        idleMode = true;
        lightOn = true;
        digitalWrite(MOSFET_PIN, HIGH);
        idleTransitionAt = now;
        return;
    }

    unsigned long duration = lightOn ? IDLE_ON_MS : IDLE_OFF_MS;
    if (now - idleTransitionAt >= duration) {
        lightOn = !lightOn;
        digitalWrite(MOSFET_PIN, lightOn ? HIGH : LOW);
        idleTransitionAt = now;
    }
}

void recordOnset(unsigned long timestamp) {
    int kept = 0;

    for (int i = 0; i < onsetCount; i++) {
        if (timestamp - onsetTimes[i] <= RHYTHM_WINDOW_MS) {
            onsetTimes[kept++] = onsetTimes[i];
        }
    }

    onsetCount = kept;

    if (onsetCount >= MAX_ONSETS) {
        memmove(
            onsetTimes,
            onsetTimes + 1,
            (MAX_ONSETS - 1) * sizeof(unsigned long)
        );

        onsetCount = MAX_ONSETS - 1;
    }

    onsetTimes[onsetCount++] = timestamp;
    lastOnsetTime = timestamp;
}

// ============================================================
// Rhythm candidate
// ============================================================

struct TempoCandidate {
    float bpm;
    float score;
    float phaseMs;
    int supportedBeats;
    bool valid;
};

bool syncLocked = false;

float trackedBpm = 0;
float nextSyncBeatMs = 0;

float rememberedBpm = 0;
unsigned long rememberedBpmTime = 0;

int switchReports = 0;
float switchCandidateBpm = 0;

unsigned long lastRhythmReport = 0;
unsigned long lastStrongEvidenceTime = 0;

float beatGridError(
    float timestamp,
    float periodMs,
    float phaseMs
) {
    float cycles =
        (timestamp - phaseMs) / periodMs;

    return timestamp -
        (phaseMs + roundf(cycles) * periodMs);
}

// ============================================================
// Tempo estimation
// ============================================================

TempoCandidate evaluateTempo(
    const unsigned long *recent,
    int count,
    float bpm
) {
    TempoCandidate best = {};
    best.valid = false;
    best.score = -1.0f;

    if (count < MIN_ONSETS_FOR_RHYTHM) {
        return best;
    }

    float periodMs = 60000.0f / bpm;
    float referenceTime = (float)recent[0];

    constexpr int MAX_BEAT_SLOTS = 32;

    for (int phaseStep = 0;
         phaseStep < PHASE_STEPS;
         phaseStep++) {

        float phaseMs =
            referenceTime +
            periodMs * phaseStep / PHASE_STEPS;

        float alignmentSum = 0;
        int alignedOnsets = 0;

        bool occupied[MAX_BEAT_SLOTS] = {};

        for (int i = 0; i < count; i++) {
            float timestamp = (float)recent[i];

            float error = fabsf(
                beatGridError(
                    timestamp,
                    periodMs,
                    phaseMs
                )
            );

            if (error > BEAT_TOLERANCE_MS) {
                continue;
            }

            alignmentSum +=
                1.0f -
                error / BEAT_TOLERANCE_MS;

            alignedOnsets++;

            int slot =
                (int)roundf(
                    (timestamp - phaseMs) /
                    periodMs
                ) + 1;

            if (slot >= 0 &&
                slot < MAX_BEAT_SLOTS) {
                occupied[slot] = true;
            }
        }

        int supportedBeats = 0;

        for (int i = 0; i < MAX_BEAT_SLOTS; i++) {
            if (occupied[i]) {
                supportedBeats++;
            }
        }

        if (supportedBeats < MIN_SUPPORTED_BEATS) {
            continue;
        }

        float alignmentScore =
            alignmentSum / count;

        float coverage =
            (float)alignedOnsets / count;

        float score =
            0.7f * alignmentScore +
            0.3f * coverage;

        if (score > best.score) {
            best.bpm = bpm;
            best.score = score;
            best.phaseMs = phaseMs;
            best.supportedBeats = supportedBeats;
            best.valid = true;
        }
    }

    return best;
}

TempoCandidate findBestTempo(
    const unsigned long *recent,
    int count
) {
    TempoCandidate best = {};
    best.score = -1.0f;

    for (int bpm = MIN_BPM;
         bpm <= MAX_BPM;
         bpm++) {

        TempoCandidate candidate =
            evaluateTempo(recent, count, bpm);

        if (candidate.valid &&
            candidate.score > best.score) {
            best = candidate;
        }
    }

    return best;
}

TempoCandidate findNearbyTempo(
    const unsigned long *recent,
    int count,
    float centerBpm
) {
    TempoCandidate best = {};
    best.score = -1.0f;

    int lower = max(
        MIN_BPM,
        (int)ceilf(
            centerBpm - TEMPO_NEAR_RANGE
        )
    );

    int upper = min(
        MAX_BPM,
        (int)floorf(
            centerBpm + TEMPO_NEAR_RANGE
        )
    );

    for (int bpm = lower;
         bpm <= upper;
         bpm++) {

        TempoCandidate candidate =
            evaluateTempo(recent, count, bpm);

        if (candidate.valid &&
            candidate.score > best.score) {
            best = candidate;
        }
    }

    return best;
}

// ============================================================
// Acquisition evidence management
// ============================================================

void resetAcquisition() {
    acquireEvidence = 0;
    acquireBpm = 0;
    acquireReports = 0;
    acquireStartTime = 0;
}

void decayAcquisition(float amount) {
    acquireEvidence = fmaxf(
        0.0f,
        acquireEvidence - amount
    );

    if (acquireEvidence <= 0) {
        resetAcquisition();
    }
}

void updateAcquisition(
    unsigned long now,
    const TempoCandidate &candidate,
    bool recentEvidence
) {
    if (!candidate.valid || !recentEvidence) {
        decayAcquisition(ACQUIRE_MISSING_DECAY);
        return;
    }

    if (candidate.score <
        ACQUIRE_MIN_CONFIDENCE) {
        decayAcquisition(ACQUIRE_WEAK_DECAY);
        return;
    }

    if (acquireBpm <= 0) {
        acquireBpm = candidate.bpm;
        acquireStartTime = now;
        acquireReports = 0;
    }

    float bpmDifference =
        fabsf(candidate.bpm - acquireBpm);

    if (bpmDifference >
        ACQUIRE_TEMPO_TOLERANCE) {

        decayAcquisition(
            ACQUIRE_TEMPO_CHANGE_DECAY
        );

        // Start considering the new candidate
        // once old evidence is exhausted.
        if (acquireEvidence <= 0) {
            acquireBpm = candidate.bpm;
            acquireStartTime = now;
        }

        return;
    }

    // Accumulate evidence even when confidence
    // is below the old 0.60 threshold.
    float gain;

    if (candidate.score >=
        ACQUIRE_STRONG_CONFIDENCE) {
        gain = 1.25f;
    } else if (candidate.score >= 0.60f) {
        gain = 1.0f;
    } else if (candidate.score >= 0.55f) {
        gain = 0.75f;
    } else {
        gain = 0.45f;
    }

    acquireEvidence = fminf(
        ACQUIRE_TARGET,
        acquireEvidence + gain
    );

    acquireReports++;

    acquireBpm =
        0.75f * acquireBpm +
        0.25f * candidate.bpm;
}

// ============================================================
// Synchronization
// ============================================================

void rememberTempo(unsigned long now) {
    if (trackedBpm > 0) {
        rememberedBpm = trackedBpm;
        rememberedBpmTime = now;
    }
}

void loseSync(unsigned long now) {
    if (syncLocked) {
        Serial.printf(
            "SYNC_LOST Time: %lu"
            " | Previous BPM: %.1f\n",
            now,
            trackedBpm
        );

        rememberTempo(now);
    }

    syncLocked = false;
    trackedBpm = 0;
    nextSyncBeatMs = 0;

    switchReports = 0;
    switchCandidateBpm = 0;

    resetAcquisition();
}

void acquireSync(
    unsigned long now,
    const TempoCandidate &candidate
) {
    trackedBpm = acquireBpm > 0 ?
        acquireBpm : candidate.bpm;

    float periodMs =
        60000.0f / trackedBpm;

    float cycles = floorf(
        ((float)now - candidate.phaseMs) /
        periodMs
    ) + 1.0f;

    nextSyncBeatMs =
        candidate.phaseMs + cycles * periodMs;

    syncLocked = true;
    lastStrongEvidenceTime = now;

    rememberTempo(now);

    Serial.printf(
        "SYNC_LOCKED Time: %lu"
        " | BPM: %.1f"
        " | Acquisition: %.1fs\n",
        now,
        trackedBpm,
        acquireStartTime > 0 ?
            (now - acquireStartTime) / 1000.0f :
            0.0f
    );

    resetAcquisition();
}

void adjustTrackedTempo(
    unsigned long now,
    const TempoCandidate &candidate
) {
    if (!candidate.valid) {
        return;
    }

    float oldPeriod =
        60000.0f / trackedBpm;

    trackedBpm +=
        TEMPO_SMOOTHING *
        (candidate.bpm - trackedBpm);

    float newPeriod =
        60000.0f / trackedBpm;

    float remainingBeats =
        (nextSyncBeatMs - (float)now) /
        oldPeriod;

    nextSyncBeatMs =
        (float)now +
        remainingBeats * newPeriod;

    float phaseError = beatGridError(
        nextSyncBeatMs,
        newPeriod,
        candidate.phaseMs
    );

    float correction =
        -phaseError * PHASE_SMOOTHING;

    correction = fmaxf(
        -MAX_PHASE_CORRECTION_MS,
        fminf(
            MAX_PHASE_CORRECTION_MS,
            correction
        )
    );

    nextSyncBeatMs += correction;

    rememberTempo(now);
}

void switchTempo(
    unsigned long now,
    const TempoCandidate &candidate
) {
    float oldBpm = trackedBpm;

    trackedBpm = candidate.bpm;

    float periodMs =
        60000.0f / trackedBpm;

    float cycles = floorf(
        ((float)now - candidate.phaseMs) /
        periodMs
    ) + 1.0f;

    nextSyncBeatMs =
        candidate.phaseMs + cycles * periodMs;

    switchReports = 0;
    switchCandidateBpm = 0;

    lastStrongEvidenceTime = now;
    rememberTempo(now);

    Serial.printf(
        "TEMPO_SWITCH Time: %lu"
        " | %.1f -> %.1f BPM\n",
        now,
        oldBpm,
        trackedBpm
    );
}

// ============================================================
// Rhythm reporting and tracking
// ============================================================

void reportRhythm(unsigned long now) {
    if (now - lastRhythmReport <
        RHYTHM_REPORT_MS) {
        return;
    }

    lastRhythmReport = now;

    unsigned long recent[MAX_ONSETS];
    int count = 0;

    for (int i = 0; i < onsetCount; i++) {
        if (now - onsetTimes[i] <=
            RHYTHM_WINDOW_MS) {
            recent[count++] = onsetTimes[i];
        }
    }

    TempoCandidate best = {};
    best.score = -1.0f;

    TempoCandidate nearby = {};
    nearby.score = -1.0f;

    if (count >= MIN_ONSETS_FOR_RHYTHM) {
        best = findBestTempo(recent, count);

        float referenceBpm = 0;

        if (syncLocked) {
            referenceBpm = trackedBpm;
        } else if (
            rememberedBpm > 0 &&
            now - rememberedBpmTime <
                TEMPO_MEMORY_MS
        ) {
            referenceBpm = rememberedBpm;
        }

        if (referenceBpm > 0) {
            nearby = findNearbyTempo(
                recent,
                count,
                referenceBpm
            );
        }
    }

    bool recentEvidence =
        lastOnsetTime != 0 &&
        now - lastOnsetTime <=
            SILENCE_GRACE_MS;

    // ---------------- SEARCHING ----------------

    if (!syncLocked) {
        TempoCandidate selected = best;

        if (nearby.valid &&
            (!best.valid ||
             nearby.score >=
                best.score -
                SWITCH_SCORE_MARGIN)) {

            selected = nearby;
        }

        updateAcquisition(
            now,
            selected,
            recentEvidence
        );

        if (selected.valid &&
            acquireEvidence >= ACQUIRE_TARGET &&
            acquireReports >= MIN_ACQUIRE_REPORTS &&
            recentEvidence) {

            acquireSync(now, selected);
        }

        if (best.valid) {
            Serial.printf(
                "RHYTHM: Candidate %.0f"
                " | Selected %.0f"
                " | Confidence %.2f"
                " | Evidence %.1f/%.1f"
                " | Onsets %d"
                " | Tracking %s\n",
                best.bpm,
                selected.valid ?
                    selected.bpm : 0.0f,
                selected.valid ?
                    selected.score : 0.0f,
                acquireEvidence,
                ACQUIRE_TARGET,
                count,
                syncLocked ?
                    "LOCKED" : "SEARCHING"
            );
        } else {
            Serial.printf(
                "RHYTHM: insufficient evidence"
                " | Onsets %d"
                " | Evidence %.1f/%.1f"
                " | Tracking SEARCHING\n",
                count,
                acquireEvidence,
                ACQUIRE_TARGET
            );
        }

        return;
    }

    // ---------------- LOCKED ----------------

    bool nearbyStrong =
        nearby.valid &&
        nearby.score >= HOLD_CONFIDENCE;

    if (recentEvidence && nearbyStrong) {
        lastStrongEvidenceTime = now;
        adjustTrackedTempo(now, nearby);
    }

    bool alternativeBetter =
        best.valid &&
        fabsf(best.bpm - trackedBpm) >
            TEMPO_NEAR_RANGE &&
        best.score >= 0.60f &&
        (!nearby.valid ||
         best.score >=
            nearby.score +
            SWITCH_SCORE_MARGIN);

    if (alternativeBetter && recentEvidence) {
        if (fabsf(
                best.bpm - switchCandidateBpm
            ) <= TEMPO_NEAR_RANGE) {
            switchReports++;
        } else {
            switchCandidateBpm = best.bpm;
            switchReports = 1;
        }

        if (switchReports >= SWITCH_REPORTS) {
            switchTempo(now, best);
        }
    } else {
        switchReports = 0;
        switchCandidateBpm = 0;
    }

    if (now - lastStrongEvidenceTime >
        MAX_HOLD_MS) {
        loseSync(now);
    }

    Serial.printf(
        "RHYTHM: Candidate %.0f"
        " | Tracked %.1f"
        " | Confidence %.2f"
        " | Onsets %d"
        " | Tracking %s\n",
        best.valid ? best.bpm : 0.0f,
        syncLocked ? trackedBpm : 0.0f,
        nearby.valid ?
            nearby.score : 0.0f,
        count,
        syncLocked ? "LOCKED" : "SEARCHING"
    );
}

// ============================================================
// SYNC_BEAT output
// ============================================================

void emitSyncBeats(unsigned long now) {
    if (!syncLocked || trackedBpm <= 0) {
        return;
    }

    if (lastOnsetTime == 0 ||
        now - lastOnsetTime >
            SILENCE_GRACE_MS) {
        return;
    }

    float periodMs =
        60000.0f / trackedBpm;

    if ((float)now >= nextSyncBeatMs) {
        Serial.printf(
            "SYNC_BEAT! Time: %lu"
            " | BPM: %.1f\n",
            now,
            trackedBpm
        );

        flashLights(now);
        nextSyncBeatMs += periodMs;

        while (nextSyncBeatMs <= (float)now) {
            nextSyncBeatMs += periodMs;
        }
    }
}

// ============================================================
// Setup
// ============================================================

void setup() {
    Serial.begin(115200);
    delay(1000);

    digitalWrite(MOSFET_PIN, LOW);
    pinMode(MOSFET_PIN, OUTPUT);

    i2s_config_t config = {};

    config.mode = (i2s_mode_t)(
        I2S_MODE_MASTER | I2S_MODE_RX
    );

    config.sample_rate = SAMPLE_RATE;
    config.bits_per_sample =
        I2S_BITS_PER_SAMPLE_32BIT;

    config.channel_format =
        I2S_CHANNEL_FMT_ONLY_LEFT;

    config.communication_format =
        I2S_COMM_FORMAT_STAND_I2S;

    config.intr_alloc_flags =
        ESP_INTR_FLAG_LEVEL1;

    config.dma_buf_count = 4;
    config.dma_buf_len = HOP_SIZE;
    config.use_apll = false;

    i2s_pin_config_t pins = {};

    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = I2S_SCK;
    pins.ws_io_num = I2S_WS;
    pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.data_in_num = I2S_SD;

    ESP_ERROR_CHECK(
        i2s_driver_install(
            I2S_PORT,
            &config,
            0,
            nullptr
        )
    );

    ESP_ERROR_CHECK(
        i2s_set_pin(I2S_PORT, &pins)
    );

    for (int i = 0; i < FFT_SIZE; i++) {
        hannWindow[i] =
            0.5f * (
                1.0f -
                cosf(
                    2.0f * PI * i /
                    (FFT_SIZE - 1)
                )
            );
    }

    Serial.println("JingleSync initialized!");
    Serial.println("Acquisition evidence enabled");
    Serial.println("Raw BEAT logging disabled");
    Serial.println("GPIO27 active: 1.5s idle ON/OFF / onset / sync beats");
}

// ============================================================
// Main loop
// ============================================================

void loop() {
    unsigned long now = millis();
    serviceLights(now);
    serviceIdleFlashes(now);

    size_t bytesRead = 0;

    esp_err_t result = i2s_read(
        I2S_PORT,
        samples,
        sizeof(samples),
        &bytesRead,
        portMAX_DELAY
    );

    now = millis();
    serviceLights(now);
    serviceIdleFlashes(now);

    if (result != ESP_OK ||
        bytesRead != sizeof(samples)) {
        emitSyncBeats(now);
        serviceLights(millis());
        return;
    }

    memmove(
        audioWindow,
        audioWindow + HOP_SIZE,
        (FFT_SIZE - HOP_SIZE) * sizeof(float)
    );

    for (int i = 0; i < HOP_SIZE; i++) {
        audioWindow[FFT_SIZE - HOP_SIZE + i] =
            (float)(samples[i] >> 8);
    }

    frameCount++;

    float mean = 0;

    for (int i = 0; i < FFT_SIZE; i++) {
        mean += audioWindow[i];
    }

    mean /= FFT_SIZE;

    float sumSquares = 0;

    for (int i = 0; i < FFT_SIZE; i++) {
        float centered =
            audioWindow[i] - mean;

        sumSquares += centered * centered;

        vReal[i] =
            centered * hannWindow[i];

        vImag[i] = 0;
    }

    float rms =
        sqrtf(sumSquares / FFT_SIZE);

    FFT.compute(FFTDirection::Forward);
    FFT.complexToMagnitude();

    float flux = 0;

    for (int i = FIRST_BIN; i <= LAST_BIN; i++) {
        float magnitude =
            vReal[i] / FFT_SIZE;

        float compressed =
            log1pf(magnitude / 1000.0f);

        float change =
            compressed - previousSpectrum[i];

        if (change > 0) {
            flux += change;
        }

        previousSpectrum[i] = compressed;
    }

    flux /= (LAST_BIN - FIRST_BIN + 1);

    float threshold = fmaxf(
        MIN_FLUX,
        averageFlux +
        SENSITIVITY * fluxDeviation
    );

    now = millis();

    bool isPeak =
        previousFlux > olderFlux &&
        previousFlux >= flux;

    bool isOnset =
        isPeak &&
        previousFlux > previousThreshold &&
        previousRms > MIN_RMS;

    if (frameCount > 63 &&
        isOnset &&
        now - lastBeatTime >=
            MIN_BEAT_INTERVAL_MS) {

        // Raw BEAT logging preserved but hidden.
        /*
        Serial.printf(
            "BEAT! Time: %lu | RMS: %.0f"
            " | Flux: %.4f | Threshold: %.4f\n",
            now,
            previousRms,
            previousFlux,
            previousThreshold
        );
        */

        recordOnset(now);
        lastBeatTime = now;
        if (!syncLocked) {
            flashLights(now);
        }
    }

    float deviation =
        fabsf(flux - averageFlux);

    averageFlux +=
        ADAPTATION *
        (flux - averageFlux);

    fluxDeviation +=
        ADAPTATION *
        (deviation - fluxDeviation);

    olderFlux = previousFlux;
    previousFlux = flux;
    previousThreshold = threshold;
    previousRms = rms;

    reportRhythm(now);
    emitSyncBeats(now);
    serviceLights(millis());
}
