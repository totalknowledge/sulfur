#include "iamf_internal.h"

const iamf_demix iamf_demix_modes[8] = {
    {1.0f, 1.0f, 0.707f, 0.707f, -1},     {0.707f, 0.707f, 0.707f, 0.707f, -1}, {1.0f, 0.866f, 0.866f, 0.866f, -1},
    {1.0f, 1.0f, 0.707f, 0.707f, -1},     {1.0f, 1.0f, 0.707f, 0.707f, 1},      {0.707f, 0.707f, 0.707f, 0.707f, 1},
    {1.0f, 0.866f, 0.866f, 0.866f, 1},    {1.0f, 1.0f, 0.707f, 0.707f, 1},
};

const float iamf_w_table[11] = {0.0f,    0.0179f, 0.0391f, 0.0658f, 0.1038f, 0.25f,
                                0.3962f, 0.4342f, 0.4609f, 0.4821f, 0.5f};

bool iamf_layout_shape(uint32_t layout, uint32_t *surround, uint32_t *lfe, uint32_t *height)
{
    static const uint8_t shapes[9][3] = {
        {1, 0, 0}, {2, 0, 0}, {5, 1, 0}, {5, 1, 2}, {5, 1, 4}, {7, 1, 0}, {7, 1, 2}, {7, 1, 4}, {3, 1, 2},
    };
    if (layout >= 9U) {
        return false;
    }
    *surround = shapes[layout][0];
    *lfe = shapes[layout][1];
    *height = shapes[layout][2];
    return true;
}

bool iamf_scalable_layout(uint32_t layout)
{
    uint32_t surround = 0U;
    uint32_t lfe = 0U;
    uint32_t height = 0U;
    return iamf_layout_shape(layout, &surround, &lfe, &height);
}

static iamf_symbol channel_symbol(sulfur_audio_channel channel, uint32_t surround, uint32_t height)
{
    bool right = false;
    switch (channel) {
    case SULFUR_AUDIO_CHANNEL_FRONT_CENTER:
        return surround == 1U ? IAMF_MONO : IAMF_C;
    case SULFUR_AUDIO_CHANNEL_FRONT_RIGHT:
        right = true;
        [[fallthrough]];
    case SULFUR_AUDIO_CHANNEL_FRONT_LEFT:
        return (iamf_symbol)((surround == 2U ? IAMF_L2 : surround == 3U ? IAMF_L3 : IAMF_L5) + right);
    case SULFUR_AUDIO_CHANNEL_SIDE_RIGHT:
        right = true;
        [[fallthrough]];
    case SULFUR_AUDIO_CHANNEL_SIDE_LEFT:
        return (iamf_symbol)((surround == 5U ? IAMF_LS5 : IAMF_LSS7) + right);
    case SULFUR_AUDIO_CHANNEL_BACK_RIGHT:
        right = true;
        [[fallthrough]];
    case SULFUR_AUDIO_CHANNEL_BACK_LEFT:
        return (iamf_symbol)(IAMF_LRS7 + right);
    case SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT:
        right = true;
        [[fallthrough]];
    case SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT:
        return (iamf_symbol)((height == 4U ? IAMF_LTF4 : surround == 3U ? IAMF_LTF3 : IAMF_LTF2) + right);
    case SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT:
        right = true;
        [[fallthrough]];
    case SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT:
        return (iamf_symbol)(IAMF_LTB4 + right);
    default:
        return IAMF_LFE;
    }
}

static uint32_t order_symbols(const iamf_symbol *candidates, uint32_t candidate_count, uint32_t coupled,
                              iamf_symbol *symbols, uint32_t *count)
{
    static const iamf_symbol lefts[] = {IAMF_L2,   IAMF_L3,   IAMF_L5,   IAMF_LS5,  IAMF_LSS7, IAMF_LRS7,
                                        IAMF_LTF2, IAMF_LTF3, IAMF_LTF4, IAMF_LTB4};
    bool used[IAMF_SYMBOL_COUNT] = {false};
    uint32_t pairs = 0U;
    *count = 0U;
    for (uint32_t index = 0U; index < candidate_count && pairs < coupled; index++) {
        iamf_symbol symbol = candidates[index];
        bool left = false;
        for (size_t probe = 0U; probe < sizeof(lefts) / sizeof(lefts[0]); probe++) {
            left = left || lefts[probe] == symbol;
        }
        for (uint32_t other = 0U; left && other < candidate_count; other++) {
            if (candidates[other] == symbol + 1 && !used[symbol + 1]) {
                symbols[(*count)++] = symbol;
                symbols[(*count)++] = (iamf_symbol)(symbol + 1);
                used[symbol] = true;
                used[symbol + 1] = true;
                pairs++;
                break;
            }
        }
    }
    for (uint32_t index = 0U; index < candidate_count; index++) {
        if (!used[candidates[index]]) {
            symbols[(*count)++] = candidates[index];
            used[candidates[index]] = true;
        }
    }
    return pairs;
}

sulfur_status iamf_layer_symbols(const sulfur_iamf_audio_element *element, uint32_t layer, iamf_symbol *symbols,
                                 uint32_t *count, uint32_t *pairs)
{
    const sulfur_iamf_layer *current = &element->layers[layer];
    uint32_t surround = 0U;
    uint32_t lfe = 0U;
    uint32_t height = 0U;
    if (!iamf_layout_shape(current->loudspeaker_layout, &surround, &lfe, &height)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    iamf_symbol candidates[IAMF_SYMBOL_COUNT];
    uint32_t candidate_count = 0U;
    if (layer == 0U) {
        sulfur_audio_format format;
        iamf_layout_channels(current->loudspeaker_layout, 0U, &format);
        for (uint32_t channel = 0U; channel < format.channel_count; channel++) {
            candidates[candidate_count++] = channel_symbol(format.channels[channel], surround, height);
        }
    } else {
        uint32_t previous_surround = 0U;
        uint32_t previous_lfe = 0U;
        uint32_t previous_height = 0U;
        iamf_layout_shape(element->layers[layer - 1U].loudspeaker_layout, &previous_surround, &previous_lfe,
                          &previous_height);
        if (surround < previous_surround || height < previous_height || lfe < previous_lfe ||
            (surround == previous_surround && height == previous_height && lfe == previous_lfe)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (previous_surround == 1U && surround >= 2U) {
            candidates[candidate_count++] = IAMF_L2;
        }
        if (previous_surround < 3U && surround >= 3U) {
            candidates[candidate_count++] = IAMF_C;
        }
        if (previous_surround < 5U && surround >= 5U) {
            candidates[candidate_count++] = IAMF_L5;
            candidates[candidate_count++] = IAMF_R5;
        }
        if (previous_surround < 7U && surround >= 7U) {
            candidates[candidate_count++] = IAMF_LSS7;
            candidates[candidate_count++] = IAMF_RSS7;
        }
        if (previous_height == 0U && height > 0U) {
            iamf_symbol top = surround == 3U ? IAMF_LTF3 : IAMF_LTF2;
            candidates[candidate_count++] = top;
            candidates[candidate_count++] = (iamf_symbol)(top + 1);
        }
        if (previous_height < 4U && height == 4U) {
            candidates[candidate_count++] = IAMF_LTF4;
            candidates[candidate_count++] = IAMF_RTF4;
        }
        if (lfe > previous_lfe) {
            candidates[candidate_count++] = IAMF_LFE;
        }
    }
    uint32_t coupled = current->substream_count == 0U ? IAMF_SYMBOL_COUNT : current->coupled_substream_count;
    uint32_t made = order_symbols(candidates, candidate_count, coupled, symbols, count);
    if (pairs != NULL) {
        *pairs = made;
    }
    uint32_t channels = current->substream_count + current->coupled_substream_count;
    return current->substream_count == 0U || channels == *count ? SULFUR_STATUS_SUCCESS
                                                                : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status iamf_output_symbols(const sulfur_iamf_audio_element *element, iamf_symbol *symbols)
{
    const sulfur_iamf_layer *top = &element->layers[element->layer_count - 1U];
    uint32_t surround = 0U;
    uint32_t lfe = 0U;
    uint32_t height = 0U;
    if (!iamf_layout_shape(top->loudspeaker_layout, &surround, &lfe, &height)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_format format;
    iamf_layout_channels(top->loudspeaker_layout, 0U, &format);
    for (uint32_t channel = 0U; channel < format.channel_count; channel++) {
        symbols[channel] = channel_symbol(format.channels[channel], surround, height);
    }
    return SULFUR_STATUS_SUCCESS;
}
