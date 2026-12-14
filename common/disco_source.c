#include <stdint.h>
#include <string.h>
#ifdef __linux__
#include "ws2811.h"
#else
#include "fakeled.h"
#endif // __linux__

#include "colours.h"
#include "common_source.h"
#include "disco_source.h"
#include "disco_input.h"

enum { BANDS = 5, WINDOW = FFT_WINDOW * DISCO_FRAMES, MAX_BLOCKS = 8 };
static int16_t stereo[DISCO_FRAMES * DISCO_CHANNELS];
static unsigned int band_boundaries[BANDS];
static double fq_statistics[FQ_STAT_LEN];
static uint_t bpm_statistics[BPM_MAX];
static uint_t bpm_slow, bpm_fast;
static float last_phase, fq_norm;
static unsigned int blocks;
static uint64_t last_signal;
static int lit;

static void reset_analysis(void)
{
    if (disco_source.aubio_tempo)
        del_aubio_tempo(disco_source.aubio_tempo);
    disco_source.aubio_tempo = new_aubio_tempo("default", WINDOW, DISCO_FRAMES, DISCO_RATE);
    if (disco_source.aubio_tempo)
        aubio_tempo_set_threshold(disco_source.aubio_tempo, ONSET_THRESHOLD);
    const int hz[BANDS] = {0, FQ_BASS, FQ_MID_BASS, FQ_MID_TREBLE, FQ_TREBLE};
    for (int i = 0; i < BANDS; ++i)
        band_boundaries[i] = hz[i] * WINDOW / DISCO_RATE;
    memset(fq_statistics, 0, sizeof(fq_statistics));
    memset(bpm_statistics, 0, sizeof(bpm_statistics));
    bpm_slow = BPM_SLOW;
    bpm_fast = BPM_FAST;
    fq_norm = FQ_NORM;
    last_phase = 0;
    blocks = 0;
}

static void recalibrate_frequencies(int width)
{
    double total = 0;
    for (int i = 0; i < FQ_STAT_LEN; ++i)
        total += fq_statistics[i];
    double cumulative = 0;
    int band = 1;
    for (int i = 0; i < FQ_STAT_LEN; ++i)
    {
        double energy = fq_statistics[i];
        while (energy > 0 && band < BANDS && cumulative + energy >= total * band / BANDS)
        {
            double fraction = (total * band / BANDS - cumulative) / energy;
            band_boundaries[band++] = (unsigned int)((i + fraction) * width);
        }
        cumulative += energy;
        fq_statistics[i] *= 0.75;
    }
}

static void recalibrate_tempo(void)
{
    uint_t total = bpm_statistics[BPM_MAX - 1];
    if (total < 3)
        return;
    uint_t sum = 0;
    bpm_slow = 0;
    for (int i = 0; i < BPM_MAX - 1; ++i)
    {
        sum += bpm_statistics[i];
        if (sum <= total / 3)
            bpm_slow = i + 1;
        if (sum > 2 * total / 3)
        {
            bpm_fast = i;
            break;
        }
    }
}

static int analyse(ws2811_led_t* result)
{
    if (!disco_source.aubio_tempo)
        return 0;
    for (int i = 0; i < DISCO_FRAMES; ++i)
    {
        float mono = (stereo[2 * i] + stereo[2 * i + 1]) * (0.5f * INT_TO_FLOAT);
        fvec_set_sample(disco_source.tempo_in, mono, i);
    }
    aubio_tempo_do(disco_source.aubio_tempo, disco_source.tempo_in, disco_source.tempo_out);
    if (aubio_silence_detection(disco_source.tempo_in, aubio_tempo_get_silence(disco_source.aubio_tempo)))
        return 0;

    ++blocks;
    uint_t current_sample = aubio_tempo_get_total_frames(disco_source.aubio_tempo);
    cvec_t* fftgrain = aubio_tempo_get_fftgrain(disco_source.aubio_tempo);
    int width = (fftgrain->length + FQ_STAT_LEN - 1) / FQ_STAT_LEN;
    float sums[BANDS] = {0};
    int band = 0;
    for (uint_t i = 0; i < fftgrain->length; ++i)
    {
        while (band + 1 < BANDS && i >= band_boundaries[band + 1])
            ++band;
        sums[band] += fftgrain->norm[i];
        fq_statistics[i / width] += fftgrain->norm[i];
    }
    int fq_max_band = 0;
    for (int i = 1; i < BANDS; ++i)
        if (sums[i] > sums[fq_max_band])
            fq_max_band = i;
    float fq_max_sum = sums[fq_max_band];
    if (fq_max_sum > fq_norm * 1.5f)
        fq_norm = fq_max_sum / 1.5f;
    if (blocks % 10000 == 0)
        recalibrate_frequencies(width);

    /* Tempo calculations */
    uint_t last_beat = aubio_tempo_get_last(disco_source.aubio_tempo);
    smpl_t beat_length = aubio_tempo_get_period(disco_source.aubio_tempo);

    /* we must get our current position in beat
     * current_sample - last_beat = how many samples we are in the new beat
     * last_beat + beat_length - current_sample = anticipated next beat  */
    float samples_remaining = last_beat + beat_length - current_sample;

    float phase = last_phase;
    if (beat_length > 0 && samples_remaining > 0)
        phase = samples_remaining / beat_length;
    if (phase > 1.0f)
        phase = 1.0f;
    last_phase = phase;

    /* Calculate color. In color gradient we have only n_bands colors for different frequencies
     * Now we shall calculate the real color to use -- it will be used for all LEDs.
     * The hue is taken from our current band. The lightness is taken from phase, i.e. at the end
     * of beat (phase == 0), all LEDs are white. The saturation is taken from current intensity
     * (fq_sum_max), so when intensity is 0, all LEDs will be black. However, we additionally
     * stipulate that saturation is always >= phase, so mid-beat, all LEDs will be murky hue based
     * on dominant band. To recap: end of phase => all white, start of phase & max intensity =>
     * pure hue, start of phase & no intensity => black, mid-beat & max intensity => lighter color,
     * mid-beat & no intensity => dark color.                                                       */
    float bpm = aubio_tempo_get_bpm(disco_source.aubio_tempo);
    if(bpm > 0) {
        if (bpm < BPM_MAX - 2) {
            bpm_statistics[(int)bpm]++;
        }
        else {
            bpm_statistics[BPM_MAX - 2]++;
        }
        bpm_statistics[BPM_MAX - 1]++;
    }
    int bpmrange = 0;
    if(bpm > bpm_slow) bpmrange++;
    if(bpm > bpm_fast) bpmrange++;
    ws2811_led_t color = disco_source.basic_source.gradient.colors[bpmrange * BANDS + fq_max_band];
    hsl_t hsl;
    rgb2hsl(color, &hsl);
    hsl.l = (1.0f - phase) * 0.5f;
    hsl.l *= hsl.l;
    float intensity = fq_max_sum / fq_norm;
    hsl.s = (intensity > 1) ? 1 : (intensity > (1.0f - phase) ? intensity : 1.0f - phase);
    *result = hsl2rgb(&hsl);
    if (blocks % 30000 == 0)
        recalibrate_tempo();
    return 1;
}

int DiscoSource_update_leds(int frame, ws2811_t* ledstrip)
{
    (void)frame;
    uint64_t now = disco_source.basic_source.current_time;
    ws2811_led_t color = 0;
    int render = 0;
    /* Audio and LED frames have independent clocks. Render only the latest result. */
    for (int i = 0; i < MAX_BLOCKS; ++i)
    {
        int reset;
        if (!DiscoInput_read(stereo, now, &reset))
            break;
        if (reset)
            reset_analysis();
        if (analyse(&color))
        {
            last_signal = now;
            render = 1;
            lit = 1;
        }
    }
    if (!render)
    {
        if (!lit || now - last_signal < 250000000ULL)
            return 0;
        lit = 0;
    }
    for (int led = 0; led < disco_source.basic_source.n_leds; ++led)
        ledstrip->channel[0].leds[led] = color;
    return 1;
}

static void DiscoSource_process_message(const char* message)
{
    if (!strcmp(message, "mode?line"))
        DiscoInput_select(DISCO_LINE);
    else if (!strcmp(message, "mode?digital"))
        DiscoInput_select(DISCO_DIGITAL);
    else if (!strcmp(message, "mode?auto"))
        DiscoInput_select(DISCO_AUTO);
}

void DiscoSource_destruct(void)
{
    DiscoInput_close();
    if (disco_source.aubio_tempo)
        del_aubio_tempo(disco_source.aubio_tempo);
    disco_source.aubio_tempo = NULL;
    del_fvec(disco_source.tempo_in);
    del_fvec(disco_source.tempo_out);
}

void DiscoSource_init(int n_leds, int time_speed, uint64_t current_time)
{
    BasicSource_init(&disco_source.basic_source, n_leds, time_speed, source_config.colors[DISCO_SOURCE], current_time);
    disco_source.tempo_out = new_fvec(1);
    disco_source.tempo_in = new_fvec(DISCO_FRAMES);
    lit = 1;
    last_signal = current_time - 250000000ULL;
    DiscoInput_select(DISCO_LINE);
}

void DiscoSource_construct()
{
    BasicSource_construct(&disco_source.basic_source);
    disco_source.basic_source.init = DiscoSource_init;
    disco_source.basic_source.update = DiscoSource_update_leds;
    disco_source.basic_source.process_message = DiscoSource_process_message;
    disco_source.basic_source.destruct = DiscoSource_destruct;
}

DiscoSource disco_source = {
    .basic_source.construct = DiscoSource_construct
};
