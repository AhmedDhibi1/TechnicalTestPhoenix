// SPDX-License-Identifier: GPL-2.0
/*
 * phoenix_mon - kprobe-based monitor for the open/openat, read and write
 * system calls, controlled through ioctl() on /dev/phoenix_mon.
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#include <linux/timekeeping.h>
#include <asm/linkage.h>
#include <asm/unistd.h>

#include "phoenix_mon.h"

#define PHX_RING_SIZE	4096	/* must be a power of two */
#define PHX_RING_MASK	(PHX_RING_SIZE - 1)

struct phx_probe {
	struct kprobe kp;
	u32 syscall;
	u32 nr;
};

struct phx_reader {
	u64 cursor;
};

/* Configuration: written under phx_cfg_lock, read locklessly by the probes. */
static DEFINE_MUTEX(phx_cfg_lock);
static u32 phx_mode = PHX_MODE_OFF;
static u32 phx_syscall = PHX_SYS_NONE;
static pid_t phx_target;
static pid_t phx_controller;

/* Event ring: phx_head is the sequence number of the next event. */
static struct phx_event *phx_ring;
static u64 phx_head;
static u64 phx_notify_head;
static DEFINE_SPINLOCK(phx_ring_lock);
static DECLARE_WAIT_QUEUE_HEAD(phx_wq);

static struct proc_dir_entry *phx_proc_dir;

/*
 * Blocking target: a bare return, equivalent to the kernel's
 * just_return_func() used by override_function_with_return(), which is not
 * exported to modules. Resuming the probed function here returns straight to
 * its caller with the value the pre-handler placed in regs->ax.
 */
void phx_return_stub(void);
asm(".text\n"
    ".type phx_return_stub, @function\n"
    ASM_FUNC_ALIGN "\n"
    "phx_return_stub:\n"
    ASM_RET
    ".size phx_return_stub, .-phx_return_stub\n");
NOKPROBE_SYMBOL(phx_return_stub);

static void phx_copy_path(char *dst, const char __user *src)
{
	size_t off = 0;

	while (off < PHX_PATH_LEN - 1) {
		unsigned long addr = (unsigned long)src + off;
		size_t chunk = min_t(size_t, PAGE_SIZE - offset_in_page(addr),
				     PHX_PATH_LEN - 1 - off);

		/*
		 * Probes run with preemption disabled and must not sleep, so
		 * page faults are not allowed. Chunks never cross a page
		 * boundary, so a string ending before an unmapped page is
		 * still copied completely.
		 */
		if (copy_from_user_nofault(dst + off, (const void __user *)addr,
					   chunk))
			break;
		if (memchr(dst + off, '\0', chunk))
			return;
		off += chunk;
	}
	dst[off] = '\0';
}

static void phx_record(const struct phx_probe *probe, struct pt_regs *uregs,
		       u32 flags)
{
	struct phx_event ev = {
		.ts_ns = ktime_get_ns(),
		.tgid = current->tgid,
		.pid = current->pid,
		.syscall = probe->syscall,
		.nr = probe->nr,
		.flags = flags,
		.args = { uregs->di, uregs->si, uregs->dx, uregs->r10 },
	};
	const char __user *path = NULL;

	get_task_comm(ev.comm, current);
	if (probe->nr == __NR_openat)
		path = (const char __user *)uregs->si;
	else if (probe->nr == __NR_open)
		path = (const char __user *)uregs->di;
	if (path)
		phx_copy_path(ev.path, path);

	spin_lock(&phx_ring_lock);
	ev.seq = phx_head;
	phx_ring[phx_head & PHX_RING_MASK] = ev;
	phx_head++;
	if (flags & PHX_EV_NOTIFY)
		WRITE_ONCE(phx_notify_head, phx_head);
	spin_unlock(&phx_ring_lock);

	if (flags & PHX_EV_NOTIFY)
		wake_up_interruptible(&phx_wq);
}

static int phx_pre_handler(struct kprobe *kp, struct pt_regs *regs)
{
	struct phx_probe *probe = container_of(kp, struct phx_probe, kp);
	/* __x64_sys_*() receive the user register frame as their only argument. */
	struct pt_regs *uregs = (struct pt_regs *)regs_get_kernel_argument(regs, 0);
	u32 mode = READ_ONCE(phx_mode);
	u32 watched = READ_ONCE(phx_syscall);
	pid_t target = READ_ONCE(phx_target);
	pid_t tgid = current->tgid;

	if (mode == PHX_MODE_LOG) {
		if (target ? tgid != target : tgid == READ_ONCE(phx_controller))
			return 0;
		phx_record(probe, uregs,
			   (watched == PHX_SYS_NONE || watched == probe->syscall) ?
			   PHX_EV_NOTIFY : 0);
		return 0;
	}

	if (mode == PHX_MODE_BLOCK && tgid == target && watched == probe->syscall) {
		phx_record(probe, uregs, PHX_EV_NOTIFY | PHX_EV_BLOCKED);
		/*
		 * Skip the syscall body: the probe sits on the first instruction
		 * of __x64_sys_*(), so the return address is still on top of the
		 * stack and the stub returns -EPERM to the syscall dispatcher.
		 * Syscalls are on the error-injection allowlist, the same
		 * mechanism used by bpf_override_return().
		 */
		regs->ax = (unsigned long)-EPERM;
		instruction_pointer_set(regs, (unsigned long)phx_return_stub);
		return 1;	/* regs->ip was changed: do not single-step */
	}
	return 0;
}

static struct phx_probe phx_probes[] = {
	{ .kp.symbol_name = "__x64_sys_openat", .syscall = PHX_SYS_OPEN, .nr = __NR_openat },
	{ .kp.symbol_name = "__x64_sys_open",   .syscall = PHX_SYS_OPEN, .nr = __NR_open },
	{ .kp.symbol_name = "__x64_sys_read",   .syscall = PHX_SYS_READ, .nr = __NR_read },
	{ .kp.symbol_name = "__x64_sys_write",  .syscall = PHX_SYS_WRITE, .nr = __NR_write },
};

static struct kprobe *phx_kps[ARRAY_SIZE(phx_probes)];

static int phx_register_probes(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(phx_probes); i++) {
		phx_probes[i].kp.pre_handler = phx_pre_handler;
		/* Start disabled: the module is loaded in off mode. */
		phx_probes[i].kp.flags = KPROBE_FLAG_DISABLED;
		phx_kps[i] = &phx_probes[i].kp;
	}
	return register_kprobes(phx_kps, ARRAY_SIZE(phx_kps));
}

static int phx_enable_probes(bool enable)
{
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(phx_probes); i++) {
		ret = enable ? enable_kprobe(phx_kps[i]) : disable_kprobe(phx_kps[i]);
		if (ret) {
			pr_err("cannot %s probe %s: %d\n", enable ? "enable" : "disable",
			       phx_kps[i]->symbol_name, ret);
			return ret;
		}
	}
	return 0;
}

static const char *phx_mode_name(u32 mode)
{
	static const char * const names[] = { "off", "log", "block" };

	return mode < ARRAY_SIZE(names) ? names[mode] : "?";
}

static int phx_set_mode(u32 mode)
{
	u32 old = phx_mode;
	int ret;

	lockdep_assert_held(&phx_cfg_lock);

	if (mode > PHX_MODE_BLOCK)
		return -EINVAL;
	if (mode == PHX_MODE_BLOCK && (phx_syscall == PHX_SYS_NONE || !phx_target))
		return -EINVAL;
	if (mode == old)
		return 0;

	if (mode == PHX_MODE_OFF) {
		ret = phx_enable_probes(false);
		if (ret)
			return ret;
		WRITE_ONCE(phx_mode, mode);
	} else {
		/* Publish the mode before the probes can fire. */
		WRITE_ONCE(phx_mode, mode);
		if (old == PHX_MODE_OFF) {
			ret = phx_enable_probes(true);
			if (ret) {
				phx_enable_probes(false);
				WRITE_ONCE(phx_mode, PHX_MODE_OFF);
				return ret;
			}
		}
	}
	pr_info("mode %s -> %s\n", phx_mode_name(old), phx_mode_name(mode));
	return 0;
}

static long phx_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct phx_config cfg;
	u32 val;
	s32 pid;
	long ret = 0;

	mutex_lock(&phx_cfg_lock);
	switch (cmd) {
	case PHX_IOC_SET_MODE:
		if (get_user(val, (u32 __user *)uarg))
			ret = -EFAULT;
		else
			ret = phx_set_mode(val);
		break;
	case PHX_IOC_SET_SYSCALL:
		if (get_user(val, (u32 __user *)uarg))
			ret = -EFAULT;
		else if (val > PHX_SYS_WRITE)
			ret = -EINVAL;
		else
			WRITE_ONCE(phx_syscall, val);
		break;
	case PHX_IOC_SET_PID:
		if (get_user(pid, (s32 __user *)uarg))
			ret = -EFAULT;
		else if (pid < 0)
			ret = -EINVAL;
		else
			WRITE_ONCE(phx_target, pid);
		break;
	case PHX_IOC_GET_CONFIG:
		memset(&cfg, 0, sizeof(cfg));
		cfg.mode = phx_mode;
		cfg.syscall = phx_syscall;
		cfg.pid = phx_target;
		if (copy_to_user(uarg, &cfg, sizeof(cfg)))
			ret = -EFAULT;
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&phx_cfg_lock);
	return ret;
}

static int phx_open(struct inode *inode, struct file *file)
{
	struct phx_reader *reader = kzalloc(sizeof(*reader), GFP_KERNEL);

	if (!reader)
		return -ENOMEM;

	spin_lock(&phx_ring_lock);
	reader->cursor = phx_head;
	spin_unlock(&phx_ring_lock);

	file->private_data = reader;
	WRITE_ONCE(phx_controller, current->tgid);
	return 0;
}

static int phx_release(struct inode *inode, struct file *file)
{
	if (READ_ONCE(phx_controller) == current->tgid)
		WRITE_ONCE(phx_controller, 0);
	kfree(file->private_data);
	return 0;
}

static bool phx_pending(const struct phx_reader *reader)
{
	return READ_ONCE(phx_notify_head) > READ_ONCE(reader->cursor);
}

static ssize_t phx_read(struct file *file, char __user *buf, size_t len,
			loff_t *ppos)
{
	struct phx_reader *reader = file->private_data;
	struct phx_event ev;
	bool found = false;

	if (len < sizeof(ev))
		return -EINVAL;

	for (;;) {
		spin_lock(&phx_ring_lock);
		/* Entries older than one ring length have been overwritten. */
		if (phx_head - reader->cursor > PHX_RING_SIZE)
			reader->cursor = phx_head - PHX_RING_SIZE;
		while (reader->cursor < phx_head) {
			const struct phx_event *e = &phx_ring[reader->cursor & PHX_RING_MASK];

			reader->cursor++;
			if (e->flags & PHX_EV_NOTIFY) {
				ev = *e;
				found = true;
				break;
			}
		}
		spin_unlock(&phx_ring_lock);

		if (found)
			break;
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		if (wait_event_interruptible(phx_wq, phx_pending(reader)))
			return -ERESTARTSYS;
	}

	if (copy_to_user(buf, &ev, sizeof(ev)))
		return -EFAULT;
	return sizeof(ev);
}

static __poll_t phx_poll(struct file *file, poll_table *wait)
{
	struct phx_reader *reader = file->private_data;

	poll_wait(file, &phx_wq, wait);
	return phx_pending(reader) ? EPOLLIN | EPOLLRDNORM : 0;
}

static const struct file_operations phx_fops = {
	.owner = THIS_MODULE,
	.open = phx_open,
	.release = phx_release,
	.read = phx_read,
	.poll = phx_poll,
	.unlocked_ioctl = phx_ioctl,
	.llseek = noop_llseek,
};

static struct miscdevice phx_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "phoenix_mon",
	.fops = &phx_fops,
	.mode = 0600,
};

/*
 * /proc/phoenix_mon/log: the seq_file position is the absolute sequence
 * number of the event, so a reader that falls behind the ring simply resumes
 * at the oldest entry still available.
 */
static void *phx_seq_start(struct seq_file *m, loff_t *pos)
{
	u64 head = READ_ONCE(phx_head);
	u64 first = head > PHX_RING_SIZE ? head - PHX_RING_SIZE : 0;

	if (*pos < first)
		*pos = first;
	return *pos < head ? pos : NULL;
}

static void *phx_seq_next(struct seq_file *m, void *v, loff_t *pos)
{
	++*pos;
	return *pos < READ_ONCE(phx_head) ? pos : NULL;
}

static void phx_seq_stop(struct seq_file *m, void *v)
{
}

static int phx_seq_show(struct seq_file *m, void *v)
{
	u64 seq = *(loff_t *)v;
	struct phx_event ev;

	spin_lock(&phx_ring_lock);
	ev = phx_ring[seq & PHX_RING_MASK];
	spin_unlock(&phx_ring_lock);
	if (ev.seq != seq)
		return 0;	/* overwritten while reading */

	seq_printf(m, "[%llu.%06llu] tgid=%d pid=%d comm=%s ",
		   ev.ts_ns / NSEC_PER_SEC, (ev.ts_ns % NSEC_PER_SEC) / NSEC_PER_USEC,
		   ev.tgid, ev.pid, ev.comm);

	switch (ev.nr) {
	case __NR_openat:
		seq_printf(m, "openat(dfd=%d, path=\"%s\", flags=0x%llx, mode=0%llo)",
			   (int)ev.args[0], ev.path, ev.args[2], ev.args[3]);
		break;
	case __NR_open:
		seq_printf(m, "open(path=\"%s\", flags=0x%llx, mode=0%llo)",
			   ev.path, ev.args[1], ev.args[2]);
		break;
	default:
		seq_printf(m, "%s(fd=%d, buf=0x%llx, count=%llu)",
			   ev.nr == __NR_read ? "read" : "write",
			   (int)ev.args[0], ev.args[1], ev.args[2]);
	}
	seq_puts(m, (ev.flags & PHX_EV_BLOCKED) ? " = BLOCKED\n" : "\n");
	return 0;
}

static const struct seq_operations phx_seq_ops = {
	.start = phx_seq_start,
	.next = phx_seq_next,
	.stop = phx_seq_stop,
	.show = phx_seq_show,
};

static int __init phx_init(void)
{
	int ret;

	phx_ring = kvcalloc(PHX_RING_SIZE, sizeof(*phx_ring), GFP_KERNEL);
	if (!phx_ring)
		return -ENOMEM;

	ret = -ENOMEM;
	phx_proc_dir = proc_mkdir("phoenix_mon", NULL);
	if (!phx_proc_dir)
		goto err_free_ring;
	if (!proc_create_seq("log", 0400, phx_proc_dir, &phx_seq_ops))
		goto err_remove_proc;

	ret = misc_register(&phx_misc);
	if (ret)
		goto err_remove_proc;

	ret = phx_register_probes();
	if (ret) {
		pr_err("register_kprobes failed: %d\n", ret);
		goto err_deregister_misc;
	}

	pr_info("loaded, mode=off\n");
	return 0;

err_deregister_misc:
	misc_deregister(&phx_misc);
err_remove_proc:
	proc_remove(phx_proc_dir);
err_free_ring:
	kvfree(phx_ring);
	return ret;
}

static void __exit phx_exit(void)
{
	/* Waits for running handlers, so the ring is no longer referenced. */
	unregister_kprobes(phx_kps, ARRAY_SIZE(phx_kps));
	misc_deregister(&phx_misc);
	proc_remove(phx_proc_dir);
	kvfree(phx_ring);
	pr_info("unloaded\n");
}

module_init(phx_init);
module_exit(phx_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ahmed Dhibi");
MODULE_DESCRIPTION("kprobe-based open/read/write syscall monitor");
