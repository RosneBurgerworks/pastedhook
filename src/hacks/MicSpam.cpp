#include "common.hpp"
#include "MiscTemporary.hpp"
#include <settings/Bool.hpp>
#include <settings/Float.hpp>
#include <settings/String.hpp>
#include <tier0/icommandline.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>

extern char **environ;

namespace hacks::tf2::micspam
{
static settings::Boolean enable{ "micspam.enable", "false" };
static settings::String file{ "micspam.file", "micspam.wav" };
static settings::Float volume{ "micspam.volume", "1.0" };
static settings::Boolean listen{ "micspam.listen", "false" };
static settings::Boolean switch_default{ "micspam.switch-default", "true" };

constexpr size_t MAX_SECONDS   = 900;
constexpr size_t CHUNK_SAMPLES = 2048;
constexpr int SFM_READ         = 0x10;
constexpr int MPG123_OK        = 0;
constexpr int MPG123_NEW_FORMAT = -11;
constexpr int MPG123_ENC_S16   = 0xD0;
constexpr int MPG123_ADD_FLAGS = 2;
constexpr long MPG123_QUIET    = 0x20;
constexpr long MPG123_SKIP_ID3V2 = 0x2000;

static const char *ROUTE_SCRIPT = R"SH(
k=default.configured.audio.source
rate=$1
switch=$2
n=$3
for t in pw-loopback pw-cat pw-cli pw-metadata; do command -v "$t" >/dev/null 2>&1 || exit 4; done
pw-cli info 0 >/dev/null 2>&1 || exit 5
getdef() { pw-metadata -n default 0 "$k" 2>/dev/null | sed -n "s/^.*value:'\(.*\)' type:.*$/\1/p" | tail -n 1; }
orig=$(getdef)
case "$orig" in *pastedhook_micspam*) orig= ;; esac
pw-loopback -n "$n" -m '[ MONO ]' -i "{ \"media.class\": \"Audio/Sink\", \"node.name\": \"${n}_sink\", \"node.description\": \"pastedhook micspam sink\", \"audio.position\": [ MONO ], \"priority.session\": 0, \"priority.driver\": 0 }" -o "{ \"media.class\": \"Audio/Source\", \"node.name\": \"$n\", \"node.description\": \"pastedhook micspam\", \"audio.position\": [ MONO ], \"priority.session\": 0, \"priority.driver\": 0 }" </dev/null >/dev/null 2>&1 &
lp=$!
fin=0
cleanup() {
  [ "$fin" = 1 ] && return
  fin=1
  if [ "$switch" = 1 ]; then
    case "$(getdef)" in *"\"$n\""*) ;; *) switch=0 ;; esac
  fi
  if [ "$switch" = 1 ]; then
    if [ -n "$orig" ]; then pw-metadata -n default 0 "$k" "$orig" Spa:String:JSON >/dev/null 2>&1; else pw-metadata -n default -d 0 "$k" >/dev/null 2>&1; fi
  fi
  kill "$lp" 2>/dev/null
  wait "$lp" 2>/dev/null
}
trap 'cleanup; exit 0' TERM INT HUP
i=0
while [ $i -lt 50 ]; do
  pw-cli ls Node 2>/dev/null | grep -q "node.name = \"${n}_sink\"" && break
  sleep 0.1
  i=$((i+1))
done
if [ $i -ge 50 ]; then cleanup; exit 3; fi
[ "$switch" = 1 ] && pw-metadata -n default 0 "$k" "{\"name\":\"$n\"}" Spa:String:JSON >/dev/null 2>&1
pw-cat --playback --raw --format s16 --rate "$rate" --channels 1 --target "${n}_sink" -P "{ \"node.name\": \"${n}_feed\", \"node.description\": \"pastedhook micspam feed\", \"node.dont-fallback\": true, \"node.dont-reconnect\": true, \"node.dont-move\": true }" - >/dev/null 2>&1
code=$?
cleanup
exit $code
)SH";

struct Pcm
{
    std::vector<int16_t> samples;
    int rate = 0;
};

struct Session
{
    std::string path;
    bool switch_default = true;
    std::atomic<bool> stop{ false };
    std::atomic<bool> live{ false };
    std::atomic<bool> finished{ false };
    std::atomic<bool> failed{ false };
    std::atomic<float> gain{ 1.0f };
    std::mutex msg_lock;
    std::vector<std::string> messages;

    void post(std::string m)
    {
        std::lock_guard<std::mutex> g(msg_lock);
        messages.push_back(std::move(m));
    }
};

static std::shared_ptr<Session> session;
static std::string failed_key;
static bool we_started_recording = false;
static ConVar *voice_loopback     = nullptr;
static ConVar *voice_enable_var   = nullptr;
static bool warned_voice_disabled = false;
static int saved_loopback         = -1;
static bool (*voice_is_recording)() = nullptr;
static bool sig_searched            = false;
static Timer tick_timer{};
static Timer record_timer{};

static void *openLib(std::initializer_list<const char *> names)
{
    for (const char *n : names)
        if (void *h = dlopen(n, RTLD_NOW | RTLD_LOCAL))
            return h;
    return nullptr;
}

static void mixDown(const int16_t *in, size_t frames, int channels, std::vector<int16_t> &out)
{
    if (channels == 1)
    {
        out.insert(out.end(), in, in + frames);
        return;
    }
    for (size_t f = 0; f < frames; ++f)
    {
        int sum = 0;
        for (int c = 0; c < channels; ++c)
            sum += in[f * channels + c];
        out.push_back((int16_t) (sum / channels));
    }
}

struct SfInfo
{
    int64_t frames;
    int samplerate;
    int channels;
    int format;
    int sections;
    int seekable;
};

static bool decodeSndfile(const std::string &path, Pcm &out, const std::atomic<bool> &stop, std::string &err)
{
    void *lib = openLib({ "libsndfile.so.1", "libsndfile.so" });
    if (!lib)
    {
        err = "libsndfile not found";
        return false;
    }
    auto sf_open        = (void *(*) (const char *, int, SfInfo *)) dlsym(lib, "sf_open");
    auto sf_readf_short = (int64_t (*)(void *, int16_t *, int64_t)) dlsym(lib, "sf_readf_short");
    auto sf_close       = (int (*)(void *)) dlsym(lib, "sf_close");
    auto sf_strerror    = (const char *(*) (void *)) dlsym(lib, "sf_strerror");
    bool ok             = false;
    if (sf_open && sf_readf_short && sf_close)
    {
        SfInfo info{};
        if (void *f = sf_open(path.c_str(), SFM_READ, &info))
        {
            if (info.channels >= 1 && info.channels <= 16 && info.samplerate >= 8000 && info.samplerate <= 192000)
            {
                out.rate         = info.samplerate;
                const size_t cap = (size_t) info.samplerate * MAX_SECONDS;
                std::vector<int16_t> buf(4096 * info.channels);
                int64_t got;
                while (!stop && out.samples.size() < cap && (got = sf_readf_short(f, buf.data(), 4096)) > 0)
                    mixDown(buf.data(), (size_t) got, info.channels, out.samples);
                ok = !out.samples.empty();
                if (!ok)
                    err = "no audio in file";
            }
            else
                err = "unsupported channel count or sample rate";
            sf_close(f);
        }
        else
            err = sf_strerror ? sf_strerror(nullptr) : "libsndfile could not open the file";
    }
    else
        err = "libsndfile is missing symbols";
    dlclose(lib);
    return ok;
}

static bool decodeMpg123(const std::string &path, Pcm &out, const std::atomic<bool> &stop, std::string &err)
{
    void *lib = openLib({ "libmpg123.so.0", "libmpg123.so" });
    if (!lib)
    {
        err = "libmpg123 not found";
        return false;
    }
    auto m_init        = (int (*)()) dlsym(lib, "mpg123_init");
    auto m_new         = (void *(*) (const char *, int *)) dlsym(lib, "mpg123_new");
    auto m_open        = (int (*)(void *, const char *)) dlsym(lib, "mpg123_open");
    auto m_getformat   = (int (*)(void *, long *, int *, int *)) dlsym(lib, "mpg123_getformat");
    auto m_format_none = (int (*)(void *)) dlsym(lib, "mpg123_format_none");
    auto m_format      = (int (*)(void *, long, int, int)) dlsym(lib, "mpg123_format");
    auto m_read        = (int (*)(void *, void *, size_t, size_t *)) dlsym(lib, "mpg123_read");
    auto m_close       = (int (*)(void *)) dlsym(lib, "mpg123_close");
    auto m_delete      = (void (*)(void *)) dlsym(lib, "mpg123_delete");
    auto m_strerror    = (const char *(*) (int)) dlsym(lib, "mpg123_plain_strerror");
    auto m_param       = (int (*)(void *, int, long, double)) dlsym(lib, "mpg123_param2");
    if (!m_param)
        m_param = (int (*)(void *, int, long, double)) dlsym(lib, "mpg123_param");
    bool ok            = false;
    if (m_new && m_open && m_getformat && m_format_none && m_format && m_read && m_close && m_delete)
    {
        if (m_init)
            m_init();
        int e   = 0;
        void *h = m_new(nullptr, &e);
        if (h)
        {
            if (m_param)
                m_param(h, MPG123_ADD_FLAGS, MPG123_QUIET | MPG123_SKIP_ID3V2, 0.0);
            long rate = 0;
            int ch = 0, enc = 0;
            if (m_open(h, path.c_str()) == MPG123_OK && m_getformat(h, &rate, &ch, &enc) == MPG123_OK && rate >= 8000 && rate <= 192000 && ch >= 1 && ch <= 2)
            {
                m_format_none(h);
                m_format(h, rate, ch, MPG123_ENC_S16);
                out.rate         = (int) rate;
                const size_t cap = (size_t) rate * MAX_SECONDS;
                std::vector<int16_t> buf(8192);
                for (;;)
                {
                    if (stop || out.samples.size() >= cap)
                        break;
                    size_t done = 0;
                    int r       = m_read(h, buf.data(), buf.size() * sizeof(int16_t), &done);
                    if (done)
                        mixDown(buf.data(), done / (sizeof(int16_t) * ch), ch, out.samples);
                    if (r == MPG123_NEW_FORMAT)
                    {
                        long nr = 0;
                        int nc = 0, ne = 0;
                        if (m_getformat(h, &nr, &nc, &ne) != MPG123_OK || nc < 1 || nc > 2)
                            break;
                        ch = nc;
                        continue;
                    }
                    if (r != MPG123_OK)
                        break;
                }
                m_close(h);
                ok = !out.samples.empty();
                if (!ok)
                    err = "no audio in file";
            }
            else
                err = m_strerror ? m_strerror(e ? e : -1) : "libmpg123 could not open the file";
            m_delete(h);
        }
        else
            err = m_strerror ? m_strerror(e) : "libmpg123 init failed";
    }
    else
        err = "libmpg123 is missing symbols";
    dlclose(lib);
    return ok;
}

static bool decode(const std::string &path, Pcm &out, const std::atomic<bool> &stop, std::string &err)
{
    if (access(path.c_str(), R_OK) != 0)
    {
        err = "cannot read " + path;
        return false;
    }
    std::string e1, e2;
    if (decodeSndfile(path, out, stop, e1))
        return true;
    out = Pcm{};
    if (decodeMpg123(path, out, stop, e2))
        return true;
    err = "decode failed (sndfile: " + e1 + ", mpg123: " + e2 + ")";
    return false;
}

static bool isSocket(const std::string &path)
{
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISSOCK(st.st_mode);
}

static std::string pipewireRuntimeDir(std::string &checked)
{
    const char *remote = getenv("PIPEWIRE_REMOTE");
    std::string sock   = remote && *remote ? remote : "pipewire-0";
    if (sock[0] == '/')
        return isSocket(sock) ? "-" : "";
    std::vector<std::string> dirs;
    for (const char *var : { "PIPEWIRE_RUNTIME_DIR", "XDG_RUNTIME_DIR" })
        if (const char *v = getenv(var); v && *v)
            dirs.emplace_back(v);
    dirs.push_back("/run/user/" + std::to_string(getuid()));
    for (auto &d : dirs)
    {
        if (isSocket(d + "/" + sock))
            return d;
        checked += (checked.empty() ? "" : ", ") + d + "/" + sock;
    }
    return "";
}

static std::string nodeName()
{
    std::string id;
    if (const char *v = getenv("CAT_BOT_ID"))
        for (const char *c = v; *c && id.size() < 16; ++c)
            if (isalnum((unsigned char) *c))
                id += *c;
    return id.empty() ? "pastedhook_micspam" : "pastedhook_micspam_b" + id;
}

static std::string routeError(int code)
{
    switch (code)
    {
    case 3:
        return "the virtual mic node never appeared; is wireplumber running for this user?";
    case 4:
        return "pw-loopback, pw-cat, pw-cli or pw-metadata is missing; install pipewire-bin";
    case 5:
        return "could not connect to PipeWire";
    default:
        return "routing helper stopped (exit " + std::to_string(code) + ")";
    }
}

static pid_t spawnRoute(int rate, bool switch_def, int &write_fd, std::string &err)
{
    std::string checked;
    std::string pw_dir = pipewireRuntimeDir(checked);
    if (pw_dir.empty())
    {
        err = "no PipeWire socket for uid " + std::to_string(getuid()) + " (checked " + checked + "); on a headless server run 'loginctl enable-linger' for the bot user so its PipeWire session stays up";
        return -1;
    }

    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0)
    {
        err = "pipe failed";
        return -1;
    }

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[0], 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    using closefrom_fn = int (*)(posix_spawn_file_actions_t *, int);
    if (auto closefrom = (closefrom_fn) dlsym(RTLD_DEFAULT, "posix_spawn_file_actions_addclosefrom_np"))
        closefrom(&fa, 3);

    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawnattr_setpgroup(&at, 0);
    sigset_t none, defaults;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&at, &none);
    sigemptyset(&defaults);
    for (int s : { SIGPIPE, SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGCHLD, SIGUSR1, SIGUSR2 })
        sigaddset(&defaults, s);
    posix_spawnattr_setsigdefault(&at, &defaults);

    std::vector<char *> env;
    for (char **e = environ; e && *e; ++e)
        if (strncmp(*e, "LD_PRELOAD=", 11) && strncmp(*e, "LD_LIBRARY_PATH=", 16) && strncmp(*e, "PIPEWIRE_RUNTIME_DIR=", 21))
            env.push_back(*e);
    std::string pw_env = "PIPEWIRE_RUNTIME_DIR=" + pw_dir;
    if (pw_dir != "-")
        env.push_back(pw_env.data());
    env.push_back(nullptr);

    std::string rate_s = std::to_string(rate), switch_s = switch_def ? "1" : "0", node = nodeName();
    char *argv[]       = { (char *) "sh", (char *) "-c", (char *) ROUTE_SCRIPT, (char *) "pastedhook-micspam", rate_s.data(), switch_s.data(), node.data(), nullptr };

    pid_t pid = -1;
    int rc    = posix_spawn(&pid, "/bin/sh", &fa, &at, argv, env.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    close(fds[0]);
    if (rc != 0)
    {
        close(fds[1]);
        err = std::string("spawn failed: ") + strerror(rc);
        return -1;
    }
    fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) | O_NONBLOCK);
    write_fd = fds[1];
    return pid;
}

static int reap(pid_t pid, int wait_ms)
{
    for (int waited = 0; waited <= wait_ms; waited += 20)
    {
        int status = 0;
        pid_t r    = waitpid(pid, &status, WNOHANG);
        if (r == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        if (r < 0)
            return -2;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return -1;
}

static void worker(std::shared_ptr<Session> s)
{
    sigset_t pipe_set;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_set, nullptr);

    Pcm pcm;
    std::string err;
    if (!decode(s->path, pcm, s->stop, err))
    {
        if (!s->stop)
        {
            s->post("micspam: " + err);
            s->failed = true;
        }
        s->finished = true;
        return;
    }
    if (s->stop)
    {
        s->finished = true;
        return;
    }
    s->post("micspam: loaded " + s->path + " (" + std::to_string(pcm.samples.size() / pcm.rate) + "s, " + std::to_string(pcm.rate) + " Hz)");

    int fd    = -1;
    pid_t pid = spawnRoute(pcm.rate, s->switch_default, fd, err);
    if (pid < 0)
    {
        s->post("micspam: " + err);
        s->failed   = true;
        s->finished = true;
        return;
    }

    std::vector<int16_t> chunk(CHUNK_SAMPLES);
    const size_t total = pcm.samples.size();
    size_t pos         = 0;
    auto started       = std::chrono::steady_clock::now();
    bool broken        = false;
    while (!s->stop)
    {
        if (!s->live && std::chrono::steady_clock::now() - started > std::chrono::milliseconds(600))
            s->live = true;
        pollfd p{ fd, POLLOUT, 0 };
        int r = poll(&p, 1, 100);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL)))
        {
            broken = true;
            break;
        }
        if (r == 0)
            continue;
        const float g  = s->gain.load();
        const size_t n = std::min(CHUNK_SAMPLES, total - pos);
        for (size_t i = 0; i < n; ++i)
        {
            float v  = pcm.samples[pos + i] * g;
            chunk[i] = (int16_t) std::clamp(v, -32768.0f, 32767.0f);
        }
        ssize_t w = write(fd, chunk.data(), n * sizeof(int16_t));
        if (w < 0)
        {
            if (errno == EAGAIN || errno == EINTR)
                continue;
            broken = true;
            break;
        }
        pos += (size_t) w / sizeof(int16_t);
        if (pos >= total)
            pos = 0;
    }
    s->live = false;
    close(fd);
    if (broken)
    {
        timespec zero{ 0, 0 };
        sigtimedwait(&pipe_set, nullptr, &zero);
    }

    int code = reap(pid, 3000);
    if (code == -1)
    {
        kill(-pid, SIGTERM);
        code = reap(pid, 1500);
    }
    if (broken && !s->stop)
    {
        s->post("micspam: " + routeError(code));
        s->failed = true;
    }
    s->finished = true;
}

static std::string resolvePath(const std::string &name)
{
    if (name.empty())
        return name;
    if (name[0] == '/')
        return name;
    if (name[0] == '~')
    {
        const char *home = getenv("HOME");
        return home ? std::string(home) + name.substr(1) : name;
    }
    return paths::getDataPath("/" + name);
}

static std::string desiredKey()
{
    return resolvePath(*file) + (*switch_default ? "|1" : "|0");
}

static bool engineRecording()
{
    if (!sig_searched)
    {
        sig_searched       = true;
        voice_is_recording = (bool (*)()) gSignatures.GetEngineSignature(sigs::voice_is_recording);
        if (!voice_is_recording)
            logging::Info("micspam: voice_is_recording signature not found, re-arming on a timer");
    }
    return voice_is_recording ? voice_is_recording() : false;
}

static void flushMessages()
{
    if (!session)
        return;
    std::vector<std::string> out;
    {
        std::lock_guard<std::mutex> g(session->msg_lock);
        out.swap(session->messages);
    }
    for (auto &m : out)
    {
        logging::Info("%s", m.c_str());
        g_ICvar->ConsoleColorPrintf(MENU_COLOR, "%s\n", m.c_str());
    }
}

static void requestStop()
{
    if (session)
        session->stop = true;
}

static void collectFinished()
{
    if (session && session->finished)
    {
        flushMessages();
        if (session->failed)
            failed_key = session->path + (session->switch_default ? "|1" : "|0");
        session.reset();
    }
}

static void start()
{
    auto s            = std::make_shared<Session>();
    s->path           = resolvePath(*file);
    s->switch_default = *switch_default;
    s->gain           = std::clamp(*volume, 0.0f, 4.0f);
    session           = s;
    failed_key.clear();
    std::thread(worker, s).detach();
}

static void restoreLoopback()
{
    if (saved_loopback >= 0 && voice_loopback)
        voice_loopback->SetValue(saved_loopback);
    saved_loopback = -1;
}

static void voiceControl(bool active)
{
    const bool in_game = g_IEngine->IsInGame();
    if (!active)
    {
        restoreLoopback();
        if (we_started_recording && in_game)
            g_IEngine->ClientCmd_Unrestricted("-voicerecord");
        we_started_recording = false;
        return;
    }
    if (!in_game)
    {
        we_started_recording = false;
        return;
    }
    if (!voice_enable_var)
        voice_enable_var = g_ICvar->FindVar("voice_enable");
    if (voice_enable_var && !voice_enable_var->GetBool() && !warned_voice_disabled)
    {
        warned_voice_disabled = true;
        g_ICvar->ConsoleColorPrintf(MENU_COLOR, "micspam: voice_enable is 0, nothing will be sent\n");
    }
    if (*listen)
    {
        if (!voice_loopback)
            voice_loopback = g_ICvar->FindVar("voice_loopback");
        if (voice_loopback && saved_loopback < 0)
        {
            saved_loopback = voice_loopback->GetInt();
            voice_loopback->SetValue(1);
        }
    }
    else
        restoreLoopback();

    const bool recording = engineRecording();
    if (!recording && (voice_is_recording || !we_started_recording) && record_timer.test_and_set(1000))
    {
        g_IEngine->ClientCmd_Unrestricted("+voicerecord");
        we_started_recording = true;
    }
}

static void Paint()
{
    if (!tick_timer.test_and_set(100))
        return;
    collectFinished();
    flushMessages();

    const bool want = *enable;
    if (session)
    {
        session->gain = std::clamp(*volume, 0.0f, 4.0f);
        if (!want || desiredKey() != session->path + (session->switch_default ? "|1" : "|0"))
            requestStop();
    }
    else if (want)
    {
        const std::string key = desiredKey();
        if (key != failed_key)
        {
            if (CommandLine()->FindParm("-nosound"))
            {
                failed_key = key;
                logging::Info("micspam: TF2 was started with -nosound, which keeps the engine from initializing voice; relaunch it without -nosound");
                g_ICvar->ConsoleColorPrintf(MENU_COLOR, "micspam: TF2 was started with -nosound, which keeps the engine from initializing voice; relaunch it without -nosound\n");
            }
            else
                start();
        }
    }
    if (!want)
    {
        failed_key.clear();
        warned_voice_disabled = false;
    }

    voiceControl(want && session && session->live && !session->stop);
}

static void LevelShutdown()
{
    we_started_recording = false;
}

static void Shutdown()
{
    requestStop();
    if (g_IEngine && g_IEngine->IsInGame() && we_started_recording)
        g_IEngine->ClientCmd_Unrestricted("-voicerecord");
    we_started_recording = false;
    restoreLoopback();
    if (session)
    {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        while (!session->finished && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        session.reset();
    }
}

static InitRoutine init([]() {
    EC::Register(EC::Paint, Paint, "micspam", EC::average);
    EC::Register(EC::LevelShutdown, LevelShutdown, "micspam", EC::average);
    EC::Register(EC::Shutdown, Shutdown, "micspam", EC::average);
});
} // namespace hacks::tf2::micspam
