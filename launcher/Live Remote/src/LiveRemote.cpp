// Live Remote - launcher for Live Remote on the MPC, by TheGreatElemonade
//
// Load it as an insert effect on any track and switch "Start" on: it starts /data/liveremote/lrmpc.sh detached,
// which stops the MPC app (and this plugin with it), runs Live Remote and brings the MPC app back when Live Remote
// exits. The audio passes through untouched.
//
// Safety:
//   * Parameter 0 ("Ready") only absorbs the MPC's 0 -> 1 -> 0 nudge on every prepare; it does nothing.
//   * "Start" acts only on a change from off to on, and not in the first 3 seconds after the plugin was created,
//     prepared or had its state loaded: opening a project never starts Live Remote by itself.
//   * The launch is fork + exec of systemd-run, nothing else in the child (the MPC app is multi-threaded).

#include "mpc_plugin.h"

#include <chrono>
#include <sys/wait.h>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

namespace {

enum ParamIndex
{
    kReady = 0,   // absorbs the host's nudge on parameter 0
    kStart,       // off -> on: start Live Remote
    kNumParams
};

double nowSeconds()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

} // namespace

class LiveRemote : public mpc::Plugin
{
public:
    LiveRemote() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::boolParam("ready", "Ready", false));
        addParam(mpc::boolParam("start", "Start", false));
        quietUntil_ = nowSeconds() + 3.0;
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)sampleRate; (void)maxBlockSize;
        quietUntil_ = nowSeconds() + 3.0;
    }

    void reset() override { quietUntil_ = nowSeconds() + 3.0; }

    void process(mpc::ProcessContext& ctx) override   // pass-through
    {
        for (int ch = 0; ch < ctx.numOutputs; ++ch)
        {
            const float* in = (ctx.inputs != nullptr && ch < ctx.numInputs) ? ctx.inputs[ch] : nullptr;
            for (int i = 0; i < ctx.numFrames; ++i) ctx.outputs[ch][i] = in ? in[i] : 0.0f;
        }
    }

    void parameterChanged(int index, float plainValue) override
    {
        if (index != kStart) return;
        const bool on = plainValue > 0.5f;
        const bool rising = on && !startOn_;
        startOn_ = on;
        if (!rising || nowSeconds() < quietUntil_ || launched_) return;
        launch();
    }

private:
    void launch()
    {
        struct stat st;
        if (stat(kScript, &st) != 0) return;   // Live Remote is not installed
        launched_ = true;
        pid_t pid = fork();
        if (pid == 0)
        {
            // systemd runs it as its own transient service: a child of the MPC app (even after setsid) sits in the
            // app's service group and is killed with it when lrmpc.sh stops the app. The fixed unit name refuses a
            // second start while one is running.
            execl("/usr/bin/systemd-run", "systemd-run", "--unit=live-remote", "--collect", "--quiet",
                  "/data/liveremote/lrmpc.sh", (char*)nullptr);
            _exit(127);
        }
        if (pid > 0)   // collect the child (systemd-run returns at once) without touching the app's own SIGCHLD
            std::thread([pid] { int status; waitpid(pid, &status, 0); }).detach();
    }

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Live Remote";
        info.vendor       = "TheGreatElemonade";   // must match plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);   // must match plugin.json "uid"
        info.version      = 1000;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        info.tailSamples  = 1;
        return info;
    }

    static constexpr char kUid[5] = "TT3y";
    static constexpr const char* kScript = "/data/liveremote/lrmpc.sh";

    double quietUntil_ = 0.0;
    bool   startOn_    = false;
    bool   launched_   = false;
};

MPC_PLUGIN_ENTRY(LiveRemote)
