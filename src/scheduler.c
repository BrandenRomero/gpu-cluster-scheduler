/* Adapted from Branden Romero's CPU scheduling assignment with OpenAI Codex. */
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int64_t Time;
enum { NONE = -1, MAX_JOBS = 10000, MAX_GPUS = 256, BOOST_INTERVAL = 25 };
typedef enum { FCFS, SJF, SRTF, RR, MLFQ, PRIORITY, LOTTERY } Policy;
static const char *const policy_names[] = {
    "fcfs", "sjf", "srtf", "rr", "mlfq", "priority", "lottery"
};
static const Time mlfq_quantum[] = {2, 4, 0};

typedef struct {
    char name[32];
    Time arrival, burst, io, priority;
    uint64_t tickets;
    Time ready_at, remaining, first, finish, wait, cpu, slice;
    uint64_t order;
    int lane, level, used_io;
} Job;

typedef struct {
    int running, segment_job;
    Time segment_start;
} Lane;

typedef struct {
    Policy policy;
    int gpus, csv, job_rows;
    Time quantum, limit;
    uint64_t random;
} Options;

static _Noreturn void fail(const char *message)
{
    fprintf(stderr, "%s\n", message);
    exit(EXIT_FAILURE);
}

static int parse_number(const char *text, Time min, Time max, Time *value)
{
    char *end;
    errno = 0;
    long long parsed = strtoll(text, &end, 10);
    if (errno || end == text || *end || parsed < min || parsed > max)
        return 0;
    *value = (Time)parsed;
    return 1;
}

static _Noreturn void invalid_row(const char *path, int line, const char *reason)
{
    fprintf(stderr, "%s:%d: %s\n", path, line, reason);
    exit(EXIT_FAILURE);
}

static int read_jobs(const char *path, Job *jobs)
{
    FILE *input = fopen(path, "r");
    if (!input) {
        perror(path);
        exit(EXIT_FAILURE);
    }
    char line[512];
    int count = 0, line_number = 0;
    while (fgets(line, sizeof line, input)) {
        ++line_number;
        if (!strchr(line, '\n') && !feof(input))
            invalid_row(path, line_number, "line is too long");
        char *comment = strchr(line, '#');
        if (comment)
            *comment = '\0';
        char *name = strtok(line, " \t\r\n");
        if (!name)
            continue;
        if (count == MAX_JOBS || strlen(name) >= sizeof jobs[count].name)
            invalid_row(path, line_number, "too many jobs or job name is too long");
        if (strcmp(name, "idle") == 0)
            invalid_row(path, line_number, "'idle' is reserved for the Gantt trace");
        for (int i = 0; i < count; ++i)
            if (strcmp(jobs[i].name, name) == 0)
                invalid_row(path, line_number, "duplicate job name");
        Job *job = &jobs[count];
        strcpy(job->name, name);
        Time tickets = 1;
        Time *const fields[] = {&job->arrival, &job->burst, &job->io, &job->priority, &tickets};
        const Time mins[] = {0, 1, 0, 0, 1};
        for (int field = 0; field < 5; ++field) {
            char *word = strtok(NULL, " \t\r\n");
            if (field == 4 && !word)
                break;
            if (!word || !parse_number(word, mins[field], 1000000000, fields[field]))
                invalid_row(path, line_number, "expected: name arrival cpu io priority [tickets]");
        }
        if (strtok(NULL, " \t\r\n"))
            invalid_row(path, line_number, "unexpected extra field");
        job->tickets = (uint64_t)tickets;
        job->ready_at = job->arrival;
        job->remaining = job->burst;
        job->first = job->finish = NONE;
        job->lane = NONE;
        ++count;
    }
    int read_error = ferror(input);
    if (fclose(input) != 0 || read_error)
        fail("Could not read the workload.");
    if (!count)
        fail("The workload contains no jobs.");
    return count;
}

/* SplitMix64 draws are repeatable. Rejection avoids uneven remainders. */
static uint64_t draw(uint64_t *seed, uint64_t total)
{
    const uint64_t cutoff = (UINT64_C(0) - total) % total;
    uint64_t value;
    do {
        value = (*seed += UINT64_C(0x9e3779b97f4a7c15));
        value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
        value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
        value ^= value >> 31;
    } while (value < cutoff);
    return value % total;
}

static int ready(const Job *job, Time now)
{
    return job->finish == NONE && job->lane == NONE && job->ready_at <= now;
}

static Time rank(const Job *job, Policy policy)
{
    switch (policy) {
    case SJF:
    case SRTF:
        return job->remaining;
    case PRIORITY:
        return job->priority;
    case MLFQ:
        return job->level;
    default:
        return 0;
    }
}

static int first_in_queue(const Job *a, const Job *b, Policy policy)
{
    Time arank = rank(a, policy), brank = rank(b, policy);
    return arank < brank || (arank == brank && a->order < b->order);
}

static int choose(Job *jobs, int count, Time now, Options *opt)
{
    if (opt->policy == LOTTERY) {
        uint64_t total = 0;
        for (int j = 0; j < count; ++j)
            if (ready(&jobs[j], now))
                total += jobs[j].tickets;
        if (!total)
            return NONE;
        uint64_t ticket = draw(&opt->random, total);
        for (int j = 0; j < count; ++j) {
            if (!ready(&jobs[j], now))
                continue;
            if (ticket < jobs[j].tickets)
                return j;
            ticket -= jobs[j].tickets;
        }
        fail("Lottery draw fell outside the ticket pool.");
    }
    int best = NONE;
    for (int j = 0; j < count; ++j)
        if (ready(&jobs[j], now) &&
            (best == NONE || first_in_queue(&jobs[j], &jobs[best], opt->policy)))
            best = j;
    return best;
}

static Time time_slice(const Job *job, const Options *opt)
{
    if (opt->policy == MLFQ)
        return mlfq_quantum[job->level];
    if (opt->policy == RR)
        return opt->quantum;
    return opt->policy == LOTTERY ? 1 : 0;
}

static void dispatch(Lane *lanes, Job *jobs, int count, Time now, Options *opt)
{
    for (int g = 0; g < opt->gpus; ++g) {
        if (lanes[g].running != NONE)
            continue;
        int next = choose(jobs, count, now, opt);
        if (next == NONE)
            break;
        jobs[next].lane = g;
        lanes[g].running = next;
    }
    if (opt->policy != SRTF && opt->policy != MLFQ && opt->policy != PRIORITY)
        return;
    for (;;) {
        int next = choose(jobs, count, now, opt);
        if (next == NONE)
            return;
        int worst = NONE;
        for (int g = 0; g < opt->gpus; ++g)
            if (lanes[g].running != NONE &&
                (worst == NONE || first_in_queue(&jobs[lanes[worst].running],
                                                 &jobs[lanes[g].running], opt->policy)))
                worst = g;
        int old = lanes[worst].running;
        if (rank(&jobs[next], opt->policy) >= rank(&jobs[old], opt->policy))
            return;
        jobs[old].lane = NONE;
        jobs[next].lane = worst;
        lanes[worst].running = next;
    }
}

static void print_segment(int lane, const Lane *state, const Job *jobs, Time end)
{
    if (state->segment_start < end)
        printf("G%d %-31s %8" PRId64 " %8" PRId64 "\n", lane + 1,
               state->segment_job == NONE ? "idle" : jobs[state->segment_job].name,
               state->segment_start, end);
}

static uint64_t reconcile_trace(Lane *lanes, const Job *jobs, Time now, const Options *opt)
{
    uint64_t switches = 0;
    for (int g = 0; g < opt->gpus; ++g) {
        Lane *lane = &lanes[g];
        if (lane->segment_job == lane->running)
            continue;
        if (lane->segment_job != NONE && lane->running != NONE)
            ++switches;
        if (!opt->csv)
            print_segment(g, lane, jobs, now);
        lane->segment_job = lane->running;
        lane->segment_start = now;
    }
    return switches;
}

static void show_summary(const Job *jobs, int count, Time now, uint64_t switches,
                         const Options *opt)
{
    double waiting = 0, response = 0, turnaround = 0;
    int finished = 0;
    if (!opt->csv)
        printf("\nJob                                 CPU     Wait Response Turnaround\n");
    for (int j = 0; j < count; ++j) {
        const Job *job = &jobs[j];
        Time r = job->first == NONE ? NONE : job->first - job->arrival;
        Time t = job->finish == NONE ? NONE : job->finish - job->arrival;
        if (!opt->csv)
            printf("%-31s %7" PRId64 " %8" PRId64 " %8" PRId64 " %10" PRId64 "\n",
                   job->name, job->cpu, job->wait, r, t);
        if (opt->job_rows)
            printf("job,%d,%" PRId64 ",%" PRId64 ",%" PRId64 "\n", j, job->wait, r, t);
        if (job->finish == NONE)
            continue;
        waiting += (double)job->wait;
        response += (double)r;
        turnaround += (double)t;
        ++finished;
    }
    double divisor = finished ? finished : 1;
    double throughput = now ? 1000.0 * finished / (double)now : 0.0;
    if (opt->csv) {
        printf("%s,%d,%" PRId64 ",%.3f,%.3f,%.3f,%" PRIu64 ",%d,%" PRId64 ",%.3f\n",
               policy_names[opt->policy], opt->gpus, opt->policy == RR ? opt->quantum : 0,
               waiting / divisor, turnaround / divisor, response / divisor,
               switches, finished, now, throughput);
    } else {
        printf("\nAverage completed jobs: waiting %.3f, turnaround %.3f, response %.3f ms\n",
               waiting / divisor, turnaround / divisor, response / divisor);
        printf("Finished %d/%d; elapsed %" PRId64 " ms; context switches %" PRIu64
               "; %.3f jobs/s (simulated)\n", finished, count, now, switches, throughput);
    }
}

static void simulate(Job *jobs, int count, Options opt)
{
    Lane lanes[MAX_GPUS];
    for (int g = 0; g < opt.gpus; ++g)
        lanes[g] = (Lane){.running = NONE, .segment_job = NONE};
    Time now = 0;
    uint64_t order = 0, switches = 0;
    int finished = 0;
    if (!opt.csv)
        printf("Gantt (%s, %d GPU slots; times in ms)\n", policy_names[opt.policy], opt.gpus);
    while (finished < count && now < opt.limit) {
        int active = 0;
        for (int j = 0; j < count; ++j) {
            if (jobs[j].finish == NONE && jobs[j].ready_at <= now)
                active = 1;
            if (ready(&jobs[j], now) && jobs[j].ready_at == now)
                jobs[j].order = order++;
        }

        /* The broken build omits this boost, so a busy top queue can starve Q2. */
#ifndef BROKEN_MLFQ
        if (opt.policy == MLFQ && now > 0 && now % BOOST_INTERVAL == 0)
            for (int j = 0; j < count; ++j)
                if (jobs[j].finish == NONE) {
                    jobs[j].level = 0;
                    jobs[j].slice = 0;
                }
#endif
        for (int g = 0; g < opt.gpus; ++g) {
            int current = lanes[g].running;
            if (current == NONE)
                continue;
            Job *job = &jobs[current];
            Time quantum = time_slice(job, &opt);
            if (!quantum || job->slice < quantum)
                continue;
            if (opt.policy == MLFQ)
                ++job->level;
            job->slice = 0;
            job->order = order++;
            job->lane = NONE;
            lanes[g].running = NONE;
        }
        dispatch(lanes, jobs, count, now, &opt);
        switches += reconcile_trace(lanes, jobs, now, &opt);

        Time next = opt.limit;
        for (int j = 0; j < count; ++j) {
            const Job *job = &jobs[j];
            if (job->finish == NONE && job->ready_at > now && job->ready_at < next)
                next = job->ready_at;
        }
        for (int g = 0; g < opt.gpus; ++g) {
            int current = lanes[g].running;
            if (current == NONE)
                continue;
            Job *job = &jobs[current];
            Time quantum = time_slice(job, &opt);
            Time change = now + job->remaining;
            if (quantum && quantum - job->slice < job->remaining)
                change = now + quantum - job->slice;
            if (change < next)
                next = change;
            if (job->first == NONE)
                job->first = now;
        }
        if (opt.policy == MLFQ && active) {
            Time boost = now + (BOOST_INTERVAL - now % BOOST_INTERVAL);
            if (boost < next)
                next = boost;
        }
        Time elapsed = next - now;
        for (int j = 0; j < count; ++j)
            if (ready(&jobs[j], now))
                jobs[j].wait += elapsed;
        for (int g = 0; g < opt.gpus; ++g) {
            int current = lanes[g].running;
            if (current == NONE)
                continue;
            Job *job = &jobs[current];
            job->remaining -= elapsed;
            job->cpu += elapsed;
            job->slice += elapsed;
            if (job->remaining)
                continue;
            if (job->io && !job->used_io) {
                if (opt.policy == MLFQ && job->level < 2 && job->slice >= time_slice(job, &opt))
                    ++job->level;
                job->used_io = 1;
                job->ready_at = next + job->io;
                job->remaining = job->burst;
                job->slice = 0;
            } else {
                job->finish = next;
                ++finished;
            }
            job->lane = NONE;
            lanes[g].running = NONE;
        }
        now = next;
    }
    if (!opt.csv)
        for (int g = 0; g < opt.gpus; ++g)
            print_segment(g, &lanes[g], jobs, now);
    show_summary(jobs, count, now, switches, &opt);
}

static void lottery_check(uint64_t seed)
{
    const uint64_t tickets[] = {50, 30, 20};
    const int rounds[] = {1000, 100000, 1000000};
    puts("quanta,job,tickets,wins,expected_percent,actual_percent,error_pp");
    for (size_t r = 0; r < sizeof rounds / sizeof rounds[0]; ++r) {
        int wins[3] = {0};
        uint64_t state = seed;
        for (int i = 0; i < rounds[r]; ++i) {
            uint64_t ticket = draw(&state, 100);
            int job = ticket < tickets[0] ? 0 : ticket < tickets[0] + tickets[1] ? 1 : 2;
            ++wins[job];
        }
        for (int j = 0; j < 3; ++j) {
            double actual = 100.0 * wins[j] / rounds[r];
            printf("%d,J%d,%" PRIu64 ",%d,%.3f,%.3f,%+.3f\n",
                   rounds[r], j + 1, tickets[j], wins[j],
                   (double)tickets[j], actual, actual - (double)tickets[j]);
        }
    }
}

static Options parse_options(int argc, char **argv)
{
    Options opt = {.gpus = 40, .quantum = 4, .limit = INT64_MAX, .random = 42};
    int policy = 0;
    while (policy <= LOTTERY && strcmp(policy_names[policy], argv[2]) != 0)
        ++policy;
    if (policy > LOTTERY)
        fail("Unknown policy. Use fcfs, sjf, srtf, rr, mlfq, priority, or lottery.");
    opt.policy = (Policy)policy;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "--csv") == 0) {
            opt.csv = 1;
            continue;
        }
        if (strcmp(argv[i], "--job-rows") == 0) {
            opt.csv = opt.job_rows = 1;
            continue;
        }
        const char *flag = argv[i];
        Time value;
        if (i + 1 >= argc || !parse_number(argv[++i], 1, 1000000000, &value))
            fail("Expected a positive integer for --gpus, --quantum, --limit, or --seed.");
        if (strcmp(flag, "--gpus") == 0 && value <= MAX_GPUS)
            opt.gpus = (int)value;
        else if (strcmp(flag, "--quantum") == 0 && opt.policy == RR)
            opt.quantum = value;
        else if (strcmp(flag, "--limit") == 0)
            opt.limit = value;
        else if (strcmp(flag, "--seed") == 0)
            opt.random = (uint64_t)value;
        else
            fail("Unknown or inapplicable option.");
    }
    return opt;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "lottery-check") == 0) {
        Time seed = 42;
        if (argc > 3 || (argc == 3 && !parse_number(argv[2], 1, 1000000000, &seed)))
            fail("Usage: scheduler lottery-check [seed]");
        lottery_check((uint64_t)seed);
        return EXIT_SUCCESS;
    }
    if (argc < 3)
        fail("Usage: scheduler WORKLOAD POLICY [--gpus N] [--quantum N] [--seed N] [--limit N] [--csv|--job-rows]\n"
             "       scheduler lottery-check [seed]");
    Options opt = parse_options(argc, argv);
    Job *jobs = calloc(MAX_JOBS, sizeof *jobs);
    if (!jobs)
        fail("Could not allocate jobs.");
    int count = read_jobs(argv[1], jobs);
    simulate(jobs, count, opt);
    free(jobs);
    return EXIT_SUCCESS;
}
