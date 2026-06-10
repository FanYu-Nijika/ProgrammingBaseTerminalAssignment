#include "tms.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WEEKS 520
#define MIN_MLP_SAMPLES 30
#define BATCH_SIZE 16

typedef struct SampleSet {
    double (*x)[TMS_MLP_INPUT];
    double *y;
    int count;
    double recent[TMS_MLP_INPUT];
    int week_count;
} SampleSet;

typedef struct ForwardCache {
    double z1[TMS_MLP_H1];
    double h1[TMS_MLP_H1];
    double z2[TMS_MLP_H2];
    double h2[TMS_MLP_H2];
    double output;
} ForwardCache;

typedef struct Gradients {
    double w1[TMS_MLP_H1][TMS_MLP_INPUT];
    double b1[TMS_MLP_H1];
    double w2[TMS_MLP_H2][TMS_MLP_H1];
    double b2[TMS_MLP_H2];
    double w3[TMS_MLP_H2];
    double b3;
} Gradients;

static uint32_t next_random(uint32_t *state)
{
    uint32_t value = *state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value;
    return value;
}

static double random_unit(uint32_t *state)
{
    return ((double)(next_random(state) & 0xFFFFFFU) / 8388608.0) - 1.0;
}

static double relu(double value)
{
    return value > 0.0 ? value : 0.0;
}

static void forward(const MlpModel *model, const double input[TMS_MLP_INPUT],
                    ForwardCache *cache)
{
    int i;
    int j;
    for (i = 0; i < TMS_MLP_H1; ++i) {
        double value = model->b1[i];
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            value += model->w1[i][j] * input[j];
        }
        cache->z1[i] = value;
        cache->h1[i] = relu(value);
    }
    for (i = 0; i < TMS_MLP_H2; ++i) {
        double value = model->b2[i];
        for (j = 0; j < TMS_MLP_H1; ++j) {
            value += model->w2[i][j] * cache->h1[j];
        }
        cache->z2[i] = value;
        cache->h2[i] = relu(value);
    }
    cache->output = model->b3;
    for (i = 0; i < TMS_MLP_H2; ++i) {
        cache->output += model->w3[i] * cache->h2[i];
    }
}

static double sample_loss(const MlpModel *model,
                          const double input[TMS_MLP_INPUT], double target)
{
    ForwardCache cache;
    double error;
    forward(model, input, &cache);
    error = cache.output - target;
    return 0.5 * error * error;
}

static void add_gradient(const MlpModel *model,
                         const double input[TMS_MLP_INPUT], double target,
                         Gradients *gradient)
{
    ForwardCache cache;
    double delta3;
    double delta2[TMS_MLP_H2];
    double delta1[TMS_MLP_H1];
    int i;
    int j;

    forward(model, input, &cache);
    delta3 = cache.output - target;
    for (i = 0; i < TMS_MLP_H2; ++i) {
        delta2[i] = model->w3[i] * delta3 * (cache.z2[i] > 0.0);
    }
    for (i = 0; i < TMS_MLP_H1; ++i) {
        double sum = 0.0;
        for (j = 0; j < TMS_MLP_H2; ++j) {
            sum += model->w2[j][i] * delta2[j];
        }
        delta1[i] = sum * (cache.z1[i] > 0.0);
    }
    for (i = 0; i < TMS_MLP_H2; ++i) {
        gradient->w3[i] += delta3 * cache.h2[i];
    }
    gradient->b3 += delta3;
    for (i = 0; i < TMS_MLP_H2; ++i) {
        for (j = 0; j < TMS_MLP_H1; ++j) {
            gradient->w2[i][j] += delta2[i] * cache.h1[j];
        }
        gradient->b2[i] += delta2[i];
    }
    for (i = 0; i < TMS_MLP_H1; ++i) {
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            gradient->w1[i][j] += delta1[i] * input[j];
        }
        gradient->b1[i] += delta1[i];
    }
}

static double gradient_norm(const Gradients *gradient)
{
    double sum = gradient->b3 * gradient->b3;
    int i;
    int j;
    for (i = 0; i < TMS_MLP_H2; ++i) {
        sum += gradient->w3[i] * gradient->w3[i] +
               gradient->b2[i] * gradient->b2[i];
        for (j = 0; j < TMS_MLP_H1; ++j) {
            sum += gradient->w2[i][j] * gradient->w2[i][j];
        }
    }
    for (i = 0; i < TMS_MLP_H1; ++i) {
        sum += gradient->b1[i] * gradient->b1[i];
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            sum += gradient->w1[i][j] * gradient->w1[i][j];
        }
    }
    return sqrt(sum);
}

static void apply_gradient(MlpModel *model, Gradients *velocity,
                           Gradients *gradient, int batch_count,
                           double learning_rate, double momentum,
                           double lambda)
{
    double norm;
    double scale;
    int i;
    int j;
    scale = 1.0 / (double)batch_count;
    gradient->b3 *= scale;
    for (i = 0; i < TMS_MLP_H2; ++i) {
        gradient->w3[i] = gradient->w3[i] * scale + lambda * model->w3[i];
        gradient->b2[i] *= scale;
        for (j = 0; j < TMS_MLP_H1; ++j) {
            gradient->w2[i][j] = gradient->w2[i][j] * scale +
                                  lambda * model->w2[i][j];
        }
    }
    for (i = 0; i < TMS_MLP_H1; ++i) {
        gradient->b1[i] *= scale;
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            gradient->w1[i][j] = gradient->w1[i][j] * scale +
                                  lambda * model->w1[i][j];
        }
    }
    norm = gradient_norm(gradient);
    if (norm > 5.0) {
        double clip = 5.0 / norm;
        gradient->b3 *= clip;
        for (i = 0; i < TMS_MLP_H2; ++i) {
            gradient->w3[i] *= clip;
            gradient->b2[i] *= clip;
            for (j = 0; j < TMS_MLP_H1; ++j) {
                gradient->w2[i][j] *= clip;
            }
        }
        for (i = 0; i < TMS_MLP_H1; ++i) {
            gradient->b1[i] *= clip;
            for (j = 0; j < TMS_MLP_INPUT; ++j) {
                gradient->w1[i][j] *= clip;
            }
        }
    }
    velocity->b3 = momentum * velocity->b3 - learning_rate * gradient->b3;
    model->b3 += velocity->b3;
    for (i = 0; i < TMS_MLP_H2; ++i) {
        velocity->w3[i] = momentum * velocity->w3[i] - learning_rate * gradient->w3[i];
        model->w3[i] += velocity->w3[i];
        velocity->b2[i] = momentum * velocity->b2[i] - learning_rate * gradient->b2[i];
        model->b2[i] += velocity->b2[i];
        for (j = 0; j < TMS_MLP_H1; ++j) {
            velocity->w2[i][j] = momentum * velocity->w2[i][j] -
                                  learning_rate * gradient->w2[i][j];
            model->w2[i][j] += velocity->w2[i][j];
        }
    }
    for (i = 0; i < TMS_MLP_H1; ++i) {
        velocity->b1[i] = momentum * velocity->b1[i] - learning_rate * gradient->b1[i];
        model->b1[i] += velocity->b1[i];
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            velocity->w1[i][j] = momentum * velocity->w1[i][j] -
                                  learning_rate * gradient->w1[i][j];
            model->w1[i][j] += velocity->w1[i][j];
        }
    }
}

void tms_mlp_reset(MlpModel *model, uint32_t seed)
{
    double scale1 = sqrt(2.0 / TMS_MLP_INPUT);
    double scale2 = sqrt(2.0 / TMS_MLP_H1);
    double scale3 = sqrt(2.0 / TMS_MLP_H2);
    int i;
    int j;
    memset(model, 0, sizeof(*model));
    if (seed == 0) {
        seed = 1;
    }
    for (i = 0; i < TMS_MLP_H1; ++i) {
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            model->w1[i][j] = random_unit(&seed) * scale1;
        }
    }
    for (i = 0; i < TMS_MLP_H2; ++i) {
        for (j = 0; j < TMS_MLP_H1; ++j) {
            model->w2[i][j] = random_unit(&seed) * scale2;
        }
        model->w3[i] = random_unit(&seed) * scale3;
    }
    for (i = 0; i < TMS_MLP_INPUT; ++i) {
        model->input_std[i] = 1.0;
    }
    model->target_std = 1.0;
    model->dirty = 1;
}

static void free_samples(SampleSet *samples)
{
    free(samples->x);
    free(samples->y);
    memset(samples, 0, sizeof(*samples));
}

static int build_samples(const AppData *app, const wchar_t *tool_id,
                         SampleSet *samples)
{
    const RecordNode *node;
    int64_t first_day = INT64_MAX;
    int64_t last_day = INT64_MIN;
    int64_t today = tms_date_to_days(tms_today());
    int weeks;
    double *series;
    int i;
    int j;
    memset(samples, 0, sizeof(*samples));
    for (node = app->records; node != NULL; node = node->next) {
        if (_wcsicmp(node->value.tool_id, tool_id) == 0) {
            int64_t day = tms_date_to_days(node->value.borrow_date);
            if (day < first_day) {
                first_day = day;
            }
            if (day > last_day) {
                last_day = day;
            }
        }
    }
    if (first_day == INT64_MAX) {
        return 0;
    }
    if (today > last_day) {
        last_day = today;
    }
    weeks = (int)((last_day - first_day) / 7) + 1;
    if (weeks > MAX_WEEKS) {
        first_day = last_day - (MAX_WEEKS - 1) * 7;
        weeks = MAX_WEEKS;
    }
    if (weeks <= TMS_MLP_INPUT) {
        return 0;
    }
    series = (double *)calloc((size_t)weeks, sizeof(double));
    if (series == NULL) {
        return 0;
    }
    for (node = app->records; node != NULL; node = node->next) {
        if (_wcsicmp(node->value.tool_id, tool_id) == 0) {
            int index = (int)((tms_date_to_days(node->value.borrow_date) - first_day) / 7);
            if (index >= 0 && index < weeks) {
                series[index] += node->value.quantity;
            }
        }
    }
    samples->count = weeks - TMS_MLP_INPUT;
    samples->x = (double (*)[TMS_MLP_INPUT])calloc((size_t)samples->count,
                                                   sizeof(*samples->x));
    samples->y = (double *)calloc((size_t)samples->count, sizeof(*samples->y));
    if (samples->x == NULL || samples->y == NULL) {
        free(series);
        free_samples(samples);
        return 0;
    }
    for (i = 0; i < samples->count; ++i) {
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            samples->x[i][j] = series[i + j];
        }
        samples->y[i] = series[i + TMS_MLP_INPUT];
    }
    for (j = 0; j < TMS_MLP_INPUT; ++j) {
        samples->recent[j] = series[weeks - TMS_MLP_INPUT + j];
    }
    samples->week_count = weeks;
    free(series);
    return 1;
}

static void normalize_samples(MlpModel *model, SampleSet *samples, int train_count)
{
    int i;
    int j;
    for (j = 0; j < TMS_MLP_INPUT; ++j) {
        double variance = 0.0;
        model->input_mean[j] = 0.0;
        for (i = 0; i < train_count; ++i) {
            model->input_mean[j] += samples->x[i][j];
        }
        model->input_mean[j] /= train_count;
        for (i = 0; i < train_count; ++i) {
            double delta = samples->x[i][j] - model->input_mean[j];
            variance += delta * delta;
        }
        model->input_std[j] = sqrt(variance / train_count);
        if (model->input_std[j] < 1e-8) {
            model->input_std[j] = 1.0;
        }
    }
    model->target_mean = 0.0;
    for (i = 0; i < train_count; ++i) {
        model->target_mean += samples->y[i];
    }
    model->target_mean /= train_count;
    {
        double variance = 0.0;
        for (i = 0; i < train_count; ++i) {
            double delta = samples->y[i] - model->target_mean;
            variance += delta * delta;
        }
        model->target_std = sqrt(variance / train_count);
        if (model->target_std < 1e-8) {
            model->target_std = 1.0;
        }
    }
    for (i = 0; i < samples->count; ++i) {
        for (j = 0; j < TMS_MLP_INPUT; ++j) {
            samples->x[i][j] = (samples->x[i][j] - model->input_mean[j]) /
                                model->input_std[j];
        }
        samples->y[i] = (samples->y[i] - model->target_mean) / model->target_std;
    }
}

static double range_loss(const MlpModel *model, const SampleSet *samples,
                         int begin, int end)
{
    double loss = 0.0;
    int i;
    if (end <= begin) {
        return DBL_MAX;
    }
    for (i = begin; i < end; ++i) {
        loss += sample_loss(model, samples->x[i], samples->y[i]);
    }
    return loss / (end - begin);
}

TmsResult tms_train_forecast_model(AppData *app, const wchar_t *tool_id,
                                   int max_epochs)
{
    SampleSet samples;
    MlpModel best;
    Gradients velocity;
    double history[TMS_LOSS_CAP];
    int history_count = 0;
    double best_loss = DBL_MAX;
    int stale_epochs = 0;
    int train_count;
    int epoch;
    int begin;
    int old_dirty;
    if (tms_find_tool(app, tool_id) == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if (!build_samples(app, tool_id, &samples) || samples.count < MIN_MLP_SAMPLES) {
        free_samples(&samples);
        return TMS_ERR_STATE;
    }
    if (max_epochs < 10) {
        max_epochs = 10;
    }
    if (max_epochs > 3000) {
        max_epochs = 3000;
    }
    old_dirty = app->model.dirty;
    tms_mlp_reset(&app->model, 20260609U ^ (uint32_t)samples.count);
    wcsncpy(app->model.tool_id, tool_id, TMS_TEXT_SMALL - 1);
    train_count = (samples.count * 80) / 100;
    if (train_count < 1) {
        train_count = samples.count - 1;
    }
    normalize_samples(&app->model, &samples, train_count);
    memset(&velocity, 0, sizeof(velocity));
    best = app->model;
    for (epoch = 0; epoch < max_epochs; ++epoch) {
        for (begin = 0; begin < train_count; begin += BATCH_SIZE) {
            Gradients gradient;
            int end = begin + BATCH_SIZE;
            int i;
            if (end > train_count) {
                end = train_count;
            }
            memset(&gradient, 0, sizeof(gradient));
            for (i = begin; i < end; ++i) {
                add_gradient(&app->model, samples.x[i], samples.y[i], &gradient);
            }
            apply_gradient(&app->model, &velocity, &gradient, end - begin,
                           0.012, 0.9, 0.0001);
        }
        {
            double validation_loss = range_loss(&app->model, &samples,
                                                train_count, samples.count);
            if (history_count < TMS_LOSS_CAP &&
                (epoch == 0 || epoch % ((max_epochs / TMS_LOSS_CAP) + 1) == 0)) {
                history[history_count++] = validation_loss;
            }
            if (validation_loss + 1e-7 < best_loss) {
                best_loss = validation_loss;
                best = app->model;
                stale_epochs = 0;
            } else {
                ++stale_epochs;
                if (stale_epochs >= 80) {
                    break;
                }
            }
        }
    }
    app->model = best;
    memcpy(app->model.losses, history, (size_t)history_count * sizeof(double));
    app->model.loss_count = history_count;
    app->model.trained = 1;
    app->model.dirty = 0;
    app->model.gradient_error = tms_mlp_gradient_check(&app->model);
    free_samples(&samples);
    if (!isfinite(best_loss) || app->model.gradient_error >= 1e-3) {
        app->model.dirty = old_dirty;
        return TMS_ERR_STATE;
    }
    tms_save_model(app);
    tms_write_audit(app, L"训练预测模型", tool_id);
    return TMS_OK;
}

static double model_predict(const MlpModel *model,
                            const double raw_input[TMS_MLP_INPUT])
{
    double input[TMS_MLP_INPUT];
    ForwardCache cache;
    int i;
    for (i = 0; i < TMS_MLP_INPUT; ++i) {
        input[i] = (raw_input[i] - model->input_mean[i]) / model->input_std[i];
    }
    forward(model, input, &cache);
    return cache.output * model->target_std + model->target_mean;
}

static double weighted_average(const double values[TMS_MLP_INPUT])
{
    double sum = 0.0;
    double weight_sum = 0.0;
    int i;
    for (i = 0; i < TMS_MLP_INPUT; ++i) {
        double weight = i + 1.0;
        sum += values[i] * weight;
        weight_sum += weight;
    }
    return sum / weight_sum;
}

TmsResult tms_forecast_demand(AppData *app, const wchar_t *tool_id,
                              DemandForecast *forecast)
{
    SampleSet samples;
    double window[TMS_MLP_INPUT] = {0};
    double maximum = 0.0;
    int i;
    int week;
    if (forecast == NULL || tms_find_tool(app, tool_id) == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    memset(forecast, 0, sizeof(*forecast));
    wcsncpy(forecast->tool_id, tool_id, TMS_TEXT_SMALL - 1);
    if (!build_samples(app, tool_id, &samples)) {
        wcscpy(forecast->message, L"没有历史记录，暂时无法预测");
        return TMS_ERR_STATE;
    }
    memcpy(window, samples.recent, sizeof(window));
    forecast->sample_count = samples.count;
    forecast->used_mlp = app->model.trained && !app->model.dirty &&
                         _wcsicmp(app->model.tool_id, tool_id) == 0 &&
                         samples.count >= MIN_MLP_SAMPLES;
    for (week = 0; week < 4; ++week) {
        double value = forecast->used_mlp ? model_predict(&app->model, window)
                                          : weighted_average(window);
        if (!isfinite(value) || value < 0.0) {
            value = 0.0;
        }
        if (value > 1000000.0) {
            value = 1000000.0;
        }
        forecast->weeks[week] = value;
        if (value > maximum) {
            maximum = value;
        }
        for (i = 0; i < TMS_MLP_INPUT - 1; ++i) {
            window[i] = window[i + 1];
        }
        window[TMS_MLP_INPUT - 1] = value;
    }
    forecast->suggested_safety_stock = (int)ceil(maximum * 1.25);
    if (forecast->used_mlp) {
        swprintf(forecast->message, TMS_TEXT_LARGE,
                 L"MLP 预测，样本 %d，梯度相对误差 %.2e",
                 samples.count, app->model.gradient_error);
    } else {
        swprintf(forecast->message, TMS_TEXT_LARGE,
                 L"样本 %d（少于 %d 或模型待训练），使用加权移动平均",
                 samples.count, MIN_MLP_SAMPLES);
    }
    free_samples(&samples);
    return TMS_OK;
}

static double relative_error(double analytic, double numeric)
{
    return fabs(analytic - numeric) /
           fmax(1e-8, fabs(analytic) + fabs(numeric));
}

static double check_parameter(MlpModel *model, double *parameter,
                              double analytic,
                              const double input[TMS_MLP_INPUT], double target)
{
    const double epsilon = 1e-5;
    double original = *parameter;
    double positive;
    double negative;
    *parameter = original + epsilon;
    positive = sample_loss(model, input, target);
    *parameter = original - epsilon;
    negative = sample_loss(model, input, target);
    *parameter = original;
    return relative_error(analytic, (positive - negative) / (2.0 * epsilon));
}

double tms_mlp_gradient_check(MlpModel *model)
{
    const double input[TMS_MLP_INPUT] = {0.3, -0.2, 0.7, 0.1, -0.4, 0.6};
    const double target = 0.35;
    Gradients gradient;
    double maximum = 0.0;
    double error;
    memset(&gradient, 0, sizeof(gradient));
    add_gradient(model, input, target, &gradient);
    error = check_parameter(model, &model->w1[0][0], gradient.w1[0][0], input, target);
    maximum = fmax(maximum, error);
    error = check_parameter(model, &model->b1[0], gradient.b1[0], input, target);
    maximum = fmax(maximum, error);
    error = check_parameter(model, &model->w2[0][0], gradient.w2[0][0], input, target);
    maximum = fmax(maximum, error);
    error = check_parameter(model, &model->b2[0], gradient.b2[0], input, target);
    maximum = fmax(maximum, error);
    error = check_parameter(model, &model->w3[0], gradient.w3[0], input, target);
    maximum = fmax(maximum, error);
    error = check_parameter(model, &model->b3, gradient.b3, input, target);
    maximum = fmax(maximum, error);
    return maximum;
}
