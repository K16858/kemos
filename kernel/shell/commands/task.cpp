#include "shell/command.hpp"
#include "task/task.hpp"

namespace {

constexpr size_t kMaxTasks = 64;

void CounterTask(void* /*arg*/) {
  Task* self = TaskCurrent();
  for (;;) {
    ++self->progress;
    SleepTicks(10);
  }
}

void SpinTask(void* /*arg*/) {
  Task* self = TaskCurrent();
  for (;;) {
    ++self->progress;
    TaskKillPoint();
  }
}

struct Demo {
  const char* name;
  TaskEntry entry;
};

const Demo kDemos[] = {
    {"counter", CounterTask},
    {"spin", SpinTask},
};

bool ParseId(const char* s, uint32_t* out) {
  if (*s < '0' || *s > '9') {
    return false;
  }
  uint32_t value = 0;
  for (; *s >= '0' && *s <= '9'; ++s) {
    value = value * 10 + static_cast<uint32_t>(*s - '0');
  }
  *out = value;
  return *s == '\0';
}

Status CmdPs(const char* /*args*/, Output& out) {
  TaskInfo tasks[kMaxTasks];
  const size_t n = TaskSnapshot(tasks, kMaxTasks);
  out.Text("ID  NAME      STATE     USER  TICKS  PROGRESS\n");
  out.BeginArray("tasks");
  for (size_t i = 0; i < n; ++i) {
    const TaskInfo& t = tasks[i];
    out.Text("%2u  ", t.id);
    PrintPadded(out, t.name, 10);
    PrintPadded(out, TaskStateName(t.state), 10);
    PrintPadded(out, t.user ? "yes" : "no", 6);
    out.Text("%5lu  %lu\n", t.ticks_run, t.progress);
    out.BeginObject();
    out.Uint("id", t.id);
    out.Str("name", t.name);
    out.Str("state", TaskStateName(t.state));
    out.Bool("user", t.user);
    out.Uint("ticks", t.ticks_run);
    out.Uint("progress", t.progress);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdSpawn(const char* args, Output& out) {
  for (const Demo& demo : kDemos) {
    if (!StrEq(args, demo.name)) {
      continue;
    }
    Task* task = TaskCreate(demo.name, demo.entry, nullptr);
    if (task == nullptr) {
      return Failure("out of memory", ErrorKind::kNoMemory);
    }
    out.Text("spawned %u\n", task->id);
    out.Uint("task", task->id);
    return Ok();
  }
  return UsageError();
}

Status CmdKill(const char* args, Output& out) {
  uint32_t id;
  if (!ParseId(args, &id)) {
    return UsageError();
  }
  switch (TaskKill(id)) {
    case 1:
      return Failure("no such task", ErrorKind::kNotFound);
    case 2:
      return Failure("cannot kill idle or the running task");
  }
  out.Text("killed %u\n", id);
  out.Uint("task", id);
  return Ok();
}

const Command kCommands[] = {
    {"ps", "list tasks", "ps", CmdPs},
    {"spawn", "start a demo task", "spawn counter|spin", CmdSpawn},
    {"kill", "terminate a task", "kill <id>", CmdKill},
};

}  // namespace

const CommandTable kTaskCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
