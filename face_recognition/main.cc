/* Copyright (c) 2023, Canaan Bright Sight Co., Ltd
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 * 1. Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 * notice, this list of conditions and the following disclaimer in the
 * documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
 * CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
 * NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#include <iostream>
#include <thread>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <thread>
#include <chrono>
#include <cstring>
#include <map>
#include <string>
#include <sys/time.h>
#include "utils.h"
#include "vi_vo.h"
#include "face_detection.h"
#include "face_recognition.h"
#include "access_control.h"
#include "access_log.h"
#include "key_control.h"
#include "touch_raw_control.h"
#include "touch_ui.h"
#include "event_ipc.h"
/* forward declarations for K2 enrollment naming functions */
static int generate_next_internal_id(char *out, size_t out_size, int *out_index);
static int append_enroll_name_map(const char *internal_id);
static int resolve_display_name(const char *internal_id, char *out, size_t out_size);
static void clear_enroll_name_files(void);

using std::cerr;
using std::cout;
using std::endl;

std::atomic<bool> isp_stop(false);
std::atomic<bool> reg_stop(false);
int flags;

// ============================================================
// KEY1 multi-frame vote recognition state machine
// ============================================================

#define VOTE_TIME_MS        500
#define MIN_TOTAL_FRAMES    3
#define PASS_RATIO          0.6f

enum VoteState
{
    VOTE_IDLE = 0,
    VOTE_RUNNING,
    VOTE_COOLDOWN
};

struct VoteUserStat
{
    int count;
    float score_sum;
};

static VoteState g_vote_state = VOTE_IDLE;
static long long g_vote_start_ms = 0;
static int g_vote_total_frames = 0;
static int g_vote_unknown_frames = 0;
static std::map<std::string, VoteUserStat> g_vote_users;

static long long get_time_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

static void vote_reset(void)
{
    g_vote_total_frames = 0;
    g_vote_unknown_frames = 0;
    g_vote_users.clear();
}

static void vote_start(void)
{
    vote_reset();
    g_vote_start_ms = get_time_ms();
    g_vote_state = VOTE_RUNNING;

    printf("\n[VOTE] KEY1 pressed, start 500ms multi-frame voting\n");
}

static void vote_update_frame(const char *name, int known, float score)
{
    if (g_vote_state != VOTE_RUNNING)
    {
        return;
    }

    g_vote_total_frames++;

    if (known && name != NULL && name[0] != '\0')
    {
        std::string user_name = name;

        if (g_vote_users.find(user_name) == g_vote_users.end())
        {
            VoteUserStat stat;
            stat.count = 0;
            stat.score_sum = 0.0f;
            g_vote_users[user_name] = stat;
        }

        g_vote_users[user_name].count++;
        g_vote_users[user_name].score_sum += score;
    }
    else
    {
        g_vote_unknown_frames++;
    }
}

static void vote_finish_and_decide(void)
{
    std::string winner_name = "";
    int winner_count = 0;
    float winner_avg_score = 0.0f;

    for (std::map<std::string, VoteUserStat>::iterator it = g_vote_users.begin();
         it != g_vote_users.end();
         ++it)
    {
        if (it->second.count > winner_count)
        {
            winner_name = it->first;
            winner_count = it->second.count;

            if (it->second.count > 0)
            {
                winner_avg_score = it->second.score_sum / it->second.count;
            }
        }
    }

    float ratio = 0.0f;
    if (g_vote_total_frames > 0)
    {
        ratio = (float)winner_count / (float)g_vote_total_frames;
    }

    printf("\n[VOTE] voting finished\n");
    printf("[VOTE] total frames  : %d\n", g_vote_total_frames);
    printf("[VOTE] unknown frames: %d\n", g_vote_unknown_frames);
    printf("[VOTE] winner        : %s\n", winner_name.c_str());
    printf("[VOTE] winner count  : %d\n", winner_count);
    printf("[VOTE] pass ratio    : %.2f\n", ratio);
    printf("[VOTE] avg score     : %.2f\n", winner_avg_score);

    if (g_vote_total_frames >= MIN_TOTAL_FRAMES &&
        winner_count > 0 &&
        ratio >= PASS_RATIO)
    {
        printf("[VOTE] result: PASS, open door\n");
        char vote_display_name[64] = {0};
        resolve_display_name(winner_name.c_str(), vote_display_name, sizeof(vote_display_name));
        process_face_result_limited(vote_display_name, 1, winner_avg_score);
        touch_ui_set_access_granted(vote_display_name);
    }
    else
    {
        printf("[VOTE] result: FAIL, alarm\n");
        process_face_result_limited("UNKNOWN", 0, 0.0f);
        touch_ui_set_stranger_alarm();
    }

    g_vote_state = VOTE_COOLDOWN;
}

// ============================================================
// terminal / keyboard helpers
// ============================================================


// ============================================================
// K2 Enrollment naming management
// ============================================================

#define ENROLL_NAME_MAP_FILE "/sharefs/face_recognize_vote/enroll_name.txt"
#define ENROLL_COUNTER_FILE  "/sharefs/face_recognize_vote/enroll_counter.txt"

static int read_enroll_counter(void)
{
    FILE *fp = fopen(ENROLL_COUNTER_FILE, "r");
    if (fp == NULL) return 0;
    int value = 0;
    if (fscanf(fp, "%d", &value) != 1) value = 0;
    fclose(fp);
    return value;
}

static int write_enroll_counter(int value)
{
    FILE *fp = fopen(ENROLL_COUNTER_FILE, "w");
    if (fp == NULL) { printf("[ENROLL] failed to write counter\n"); return -1; }
    fprintf(fp, "%d\n", value);
    fclose(fp);
    return 0;
}

static int generate_next_internal_id(char *out, size_t out_size, int *out_index)
{
    int counter = read_enroll_counter();
    int next = counter + 1;
    snprintf(out, out_size, "user-%03d", next);
    if (out_index != NULL) *out_index = next;
    return 0;
}

static int append_enroll_name_map(const char *internal_id)
{
    FILE *fp = fopen(ENROLL_NAME_MAP_FILE, "a");
    if (fp == NULL) { printf("[ENROLL] failed to open enroll_name.txt\n"); return -1; }
    fprintf(fp, "%s,%s\n", internal_id, internal_id);
    fclose(fp);
    return 0;
}

static int resolve_display_name(const char *internal_id, char *out, size_t out_size)
{
    FILE *fp = fopen(ENROLL_NAME_MAP_FILE, "r");
    if (fp == NULL) { snprintf(out, out_size, "%s", internal_id); return 0; }
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), fp) != NULL) {
        /* Remove trailing newline */
        size_t len = strlen(line);
        if (len > 0 && line[len-1] == '\n') line[len-1] = '\0';
        char *comma = strchr(line, ',');
        if (comma == NULL) continue;
        *comma = '\0';
        char *key = line;
        char *val = comma + 1;
        if (strcmp(key, internal_id) == 0) {
            snprintf(out, out_size, "%s", val);
            found = 1;
            break;
        }
    }
    fclose(fp);
    if (!found) snprintf(out, out_size, "%s", internal_id);
    return 0;
}

static void clear_enroll_name_files(void)
{
    remove(ENROLL_NAME_MAP_FILE);
    remove(ENROLL_COUNTER_FILE);
    printf("[ENROLL] name map and counter cleared\n");
}



// ============================================================
// K2 Enrollment: enroll current face with internal ID
// ============================================================

static int enroll_current_face_with_internal_id(FaceRecognition &face_recg, 
    vector<FaceDetectionInfo> &det_results, const char *internal_id,
    char *argv[], float recg_thres)
{
    if (det_results.size() == 0)
    {
        printf("[ENROLL] FAILED: no face detected\n");
        return -1;
    }

    float max_area_face = 0;
    int max_id_face = -1;

    for (int i = 0; i < (int)det_results.size(); ++i)
    {
        float area_i = det_results[i].bbox.w * det_results[i].bbox.h;
        if (area_i > max_area_face)
        {
            max_area_face = area_i;
            max_id_face = i;
        }
    }

    if (max_id_face < 0)
    {
        printf("[ENROLL] FAILED: no valid face\n");
        return -2;
    }

    if (det_results.size() > 1)
    {
        printf("[ENROLL] multiple faces detected, use max area face\n");
    }

    face_recg.pre_process(det_results[max_id_face].sparse_kps.points);
    face_recg.inference();

    FaceRecognitionInfo recg_result;
    face_recg.database_search(recg_result);

    if (recg_result.score > recg_thres)
    {
        printf("[ENROLL] FAILED: face already registered, name=%s, score=%.2f\n",
               recg_result.name.c_str(), recg_result.score);
        return -3;
    }

    face_recg.database_insert_with_name(argv[9], internal_id);
    return 0;
}



void set_terminal_mode(bool buffered) {
    struct termios t;
    tcgetattr(STDIN_FILENO, &t);

    if (buffered) {
        t.c_lflag |= ICANON | ECHO;
    } else {
        t.c_lflag &= ~(ICANON | ECHO);
    }

    tcsetattr(STDIN_FILENO, TCSANOW, &t);
}

void set_read_block_mode(bool blocked)
{
    if (flags != -1)
    {
        if (blocked)
        {
            flags &= ~O_NONBLOCK;
            fcntl(STDIN_FILENO, F_SETFL, flags);
        }
        else
        {
            flags |= O_NONBLOCK;
            fcntl(STDIN_FILENO, F_SETFL, flags);
        }
    }
}

void print_usage(const char *name)
{
    cout << "Usage: " << name << " <kmodel_det> <det_thres> <nms_thres> <kmodel_recg> <max_register_face> <recg_thres> <input_mode> <debug_mode> <db_dir>" << endl
         << "Options:" << endl
         << "  kmodel_det               kmodel path\n"
         << "  det_thres                detection threshold\n"
         << "  nms_thres                nms threshold\n"
         << "  kmodel_recg              recognition kmodel path\n"
         << "  max_register_face        max faces in database\n"
         << "  recg_thres               recognition threshold\n"
         << "  input_mode               image path or None\n"
         << "  debug_mode               0:none 1:timing 2:full\n"
         << "  db_dir                   database directory\n"
         << "\n"
         << endl;
}

void video_proc(char *argv[])
{
    vivcap_start();
    k_video_frame_info vf_info;
    void *pic_vaddr = NULL;
    memset(&vf_info, 0, sizeof(vf_info));
    vf_info.v_frame.width = osd_width;
    vf_info.v_frame.height = osd_height;
    vf_info.v_frame.stride[0] = osd_width;
    vf_info.v_frame.pixel_format = PIXEL_FORMAT_ARGB_8888;
    block = vo_insert_frame(&vf_info, &pic_vaddr);

    size_t paddr = 0;
    void *vaddr = nullptr;
    size_t size = SENSOR_CHANNEL * SENSOR_HEIGHT * SENSOR_WIDTH;
    int ret = kd_mpi_sys_mmz_alloc_cached(&paddr, &vaddr, "allocate", "anonymous", size);
    if (ret)
    {
        std::cerr << "physical_memory_block::allocate failed: ret = " << ret << ", errno = " << strerror(errno) << std::endl;
        std::abort();
    }

    int flags_local = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags_local == -1)
    {
        cerr << "Failed to get flags for stdin." << endl;
    }
    set_terminal_mode(false);
    set_read_block_mode(false);

    FaceDetection face_det(argv[1], atof(argv[2]),atof(argv[3]), {SENSOR_CHANNEL, SENSOR_HEIGHT, SENSOR_WIDTH}, reinterpret_cast<uintptr_t>(vaddr), reinterpret_cast<uintptr_t>(paddr), atoi(argv[8]));

    int max_register_face = atoi(argv[5]);
    float recg_thres = atof(argv[6]);
    FaceRecognition face_recg(argv[4],atoi(argv[5]),recg_thres, {SENSOR_CHANNEL, SENSOR_HEIGHT, SENSOR_WIDTH}, reinterpret_cast<uintptr_t>(vaddr), reinterpret_cast<uintptr_t>(paddr), atoi(argv[8]));
    face_recg.database_init(argv[9]);

    vector<FaceDetectionInfo> det_results;
    access_log_init();

    // KEY1 init
    int key_ret = key_init();
    if (key_ret == 0)
    {
        printf("[MAIN] KEY1 mode enabled: press KEY1 to start 500ms vote recognition\n");
    }
    else
    {
        printf("[MAIN] KEY1 init failed, running without vote mode\n");
    }

    // Touch UI init
    touch_raw_init();
    touch_ui_init();
    touch_ui_time_init();
    touch_ui_set_entry();
    event_ipc_init();

    while (!isp_stop)
    {
        ScopedTiming st("total time", 1);
        {
            ScopedTiming st("read capture", atoi(argv[8]));
            memset(&dump_info, 0, sizeof(k_video_frame_info));
            ret = kd_mpi_vicap_dump_frame(vicap_dev, VICAP_CHN_ID_1, VICAP_DUMP_YUV, &dump_info, 1000);
            if (ret)
            {
                printf("sample_vicap...kd_mpi_vicap_dump_frame failed.\n");
                continue;
            }
        }

        {
            ScopedTiming st("isp copy", atoi(argv[8]));
            auto vbvaddr = kd_mpi_sys_mmap_cached(dump_info.v_frame.phys_addr[0], size);
            memcpy(vaddr, (void *)vbvaddr, SENSOR_HEIGHT * SENSOR_WIDTH * 3);
            kd_mpi_sys_munmap(vbvaddr, size);
        }

        det_results.clear();

        face_det.pre_process();
        face_det.inference();
        face_det.post_process({SENSOR_WIDTH, SENSOR_HEIGHT}, det_results);

        cv::Mat osd_frame(osd_height, osd_width, CV_8UC4, cv::Scalar(0, 0, 0, 0));

        // --- Poll touch and update UI timeout ---
        touch_raw_poll();
        touch_ui_update_timeout();

        // --- Entry screen: show entry UI, wait for K3 ---
        if (touch_ui_is_entry())
        {
            if (key_ret == 0 && key3_get_press_event())
            {
                touch_ui_set_home();
                printf("[MAIN] K3 pressed, entering normal mode\n");
            }
            /* Skip vote/enroll/face recognition while on entry screen */
        }
        else
        {

        // --- KEY1 vote state machine ---
        if (key_ret == 0)
        {
            if (g_vote_state == VOTE_IDLE)
            {
                int k1_pressed = key_get_press_event();
                int touch_rec = touch_raw_recognize_pressed();
                int key1_pressed_final = k1_pressed || touch_rec;

                if (key1_pressed_final)
                {
                    printf("[VOTE] start source: key1=%d touch_rec=%d final=%d\n",
                           k1_pressed, touch_rec, key1_pressed_final);
                    vote_start();
                    touch_ui_set_recognizing();
                }
            }
            else if (g_vote_state == VOTE_RUNNING)
            {
                long long now_ms = get_time_ms();
                if (now_ms - g_vote_start_ms >= VOTE_TIME_MS)
                {
                    vote_finish_and_decide();
                }
            }
            else if (g_vote_state == VOTE_COOLDOWN)
            {
                if (!key_is_pressed())
                {
                    g_vote_state = VOTE_IDLE;
                    printf("[VOTE] cooldown finished, ready for next recognition\n");
                }
            }
        }

        if (key2_get_long_press_event() || touch_raw_enroll_long_pressed_once())
        {
            printf("[ENROLL] long press detected, start enroll\n");

            char internal_id[64] = {0};
            int next_index = 0;

            if (generate_next_internal_id(internal_id, sizeof(internal_id), &next_index) != 0)
            {
                printf("[ENROLL] FAILED: generate internal id failed\n");
            }
            else
            {
                int ret = enroll_current_face_with_internal_id(face_recg, det_results, internal_id, argv, recg_thres);

                if (ret == 0)
                {
                    append_enroll_name_map(internal_id);
                    write_enroll_counter(next_index);

                    printf("[ENROLL] SUCCESS internal_id=%s\n", internal_id);
                    char enroll_display_name[64] = {0};
                    resolve_display_name(internal_id, enroll_display_name, sizeof(enroll_display_name));
                    touch_ui_set_enroll_success(enroll_display_name);
                }
                else
                {
                    printf("[ENROLL] FAILED ret=%d internal_id=%s\n", ret, internal_id);
                    touch_ui_set_enroll_failed();
                }
            }
        }

        // --- per-frame best face for vote ---
        int frame_known = 0;
        std::string frame_best_name = "UNKNOWN";
        float frame_best_score = 0.0f;

        char ch;
        if (read(STDIN_FILENO, &ch, 1) > 0)
        {
            if (ch == 'i')
            {
                if (det_results.size() == 0)
                {
                    cerr << "no face detected, registration failed" << endl;
                    continue;
                }

                float max_area_face = 0;
                int max_id_face = -1;

                for (int i = 0; i < det_results.size(); ++i)
                {
                    float area_i = det_results[i].bbox.w * det_results[i].bbox.h;
                    if (area_i > max_area_face)
                    {
                        max_area_face = area_i;
                        max_id_face = i;
                    }
                }

                if (max_id_face < 0)
                {
                    cerr << "no valid face, registration failed" << endl;
                    continue;
                }

                face_recg.pre_process(det_results[max_id_face].sparse_kps.points);
                face_recg.inference();

                FaceRecognitionInfo recg_result;
                face_recg.database_search(recg_result);

                string ret_name = "unknown";
                if (recg_result.score > recg_thres)
                {
                    ret_name = recg_result.name;
                }

                set_terminal_mode(true);
                set_read_block_mode(true);

                if (ret_name == "unknown" && face_recg.valid_register_face_ < max_register_face)
                {
                    face_recg.database_insert(argv[9]);
                }
                else
                {
                    cerr << "registration failed" << endl;

                    if (ret_name != "unknown")
                    {
                        cerr << "face registered" << endl;
                    }
                    else if (face_recg.valid_register_face_ >= max_register_face)
                    {
                        cerr << "face database full" << endl;
                    }
                }

                std::this_thread::sleep_for(std::chrono::seconds(3));

                set_read_block_mode(false);
                set_terminal_mode(false);
            }
            else if (ch == 'r')
            {
                face_recg.database_reset(argv[9]);
                clear_enroll_name_files();
                std::this_thread::sleep_for(std::chrono::seconds(3));
            }
            else if (ch == 27)
            {
                reg_stop = true;
            }
        }
        else
        {
            for (int i = 0; i < det_results.size(); ++i)
            {
                face_recg.pre_process(det_results[i].sparse_kps.points);
                face_recg.inference();

                FaceRecognitionInfo recg_result;
                face_recg.database_search(recg_result);

                const char *recg_name = recg_result.name.c_str();

                int known = (recg_result.score > recg_thres &&
                     strcmp(recg_name, "unknown") != 0 &&
                     strcmp(recg_name, "UNKNOWN") != 0);

                // collect best known face for vote (removed per-frame process_face_result_limited)
                if (known && recg_result.score > frame_best_score)
                {
                    frame_known = 1;
                    frame_best_name = recg_result.name;
                    frame_best_score = recg_result.score;
                }

                /* Resolve display name for OSD drawing */
                char osd_display_name[64] = {0};
                if (known && strcmp(recg_result.name.c_str(), "unknown") != 0) {
                    resolve_display_name(recg_result.name.c_str(), osd_display_name, sizeof(osd_display_name));
                } else {
                    snprintf(osd_display_name, sizeof(osd_display_name), "%s", recg_result.name.c_str());
                }
                FaceRecognitionInfo draw_recg_result = recg_result;
                draw_recg_result.name = osd_display_name;

                ScopedTiming st("osd draw", atoi(argv[8]));

                cv::rotate(osd_frame, osd_frame, cv::ROTATE_90_COUNTERCLOCKWISE);
                face_recg.draw_result(osd_frame, det_results[i].bbox, draw_recg_result, false);
                cv::rotate(osd_frame, osd_frame, cv::ROTATE_90_CLOCKWISE);
            }

            // feed frame result to vote if running
            if (g_vote_state == VOTE_RUNNING)
            {
                if (det_results.size() == 0)
                {
                    vote_update_frame("UNKNOWN", 0, 0.0f);
                }
                else
                {
                    vote_update_frame(frame_best_name.c_str(), frame_known, frame_best_score);
                }
            }
        }

        } /* end of non-entry-screen block */


        {
            ScopedTiming st("osd copy", atoi(argv[8]));
            /* Draw touch UI overlay (buttons + status, or entry screen) */
            touch_ui_draw(&osd_frame);
            memcpy(pic_vaddr, osd_frame.data, osd_width * osd_height * 4);
            kd_mpi_vo_chn_insert_frame(osd_id + 3, &vf_info);
            ret = kd_mpi_vicap_dump_release(vicap_dev, VICAP_CHN_ID_1, &dump_info);
            if (ret)
            {
                printf("sample_vicap...kd_mpi_vicap_dump_release failed.\n");
            }
        }
        access_control_poll();
    }

    vo_osd_release_block();
    vivcap_stop();

    key_close();
    touch_raw_close();
    event_ipc_close();

    ret = kd_mpi_sys_mmz_free(paddr, vaddr);
    if (ret)
    {
        std::cerr << "free failed: ret = " << ret << ", errno = " << strerror(errno) << std::endl;
        std::abort();
    }
}

int main(int argc, char *argv[])
{
    std::cout << "case " << argv[0] << " built at " << __DATE__ << " " << __TIME__ << std::endl;
    std::cout << "Press 'i' to register." << std::endl;
    std::cout << "Press 'r' to reset." << std::endl;
    std::cout << "Press 'ESC' to exit." << std::endl;
    if (argc != 10)
    {
        print_usage(argv[0]);
        return -1;
    }

    if (strcmp(argv[7], "None") == 0)
    {
        std::thread thread_isp(video_proc, argv);
        while(!reg_stop)
        {
            usleep(10000);
        }

        isp_stop = true;
        thread_isp.join();
        set_read_block_mode(true);
        set_terminal_mode(true);
    }
    else
    {
        // If necessary, it can be realized according to face_verification
    }
    return 0;
}
