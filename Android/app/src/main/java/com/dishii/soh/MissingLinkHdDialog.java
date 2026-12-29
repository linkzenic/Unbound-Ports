package com.dishii.soh;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Handler;
import android.os.Looper;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import java.io.*;
import java.lang.ref.WeakReference;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/** Native Android dialog launched from Enhancements > Missing Link. Never restarts a playtest. */
final class MissingLinkHdDialog {
    private static final Handler UI = new Handler(Looper.getMainLooper());
    private static Job active;
    private static final class Job {
        final boolean basePack;
        Job(boolean basePack) { this.basePack = basePack; }
        final AtomicBoolean cancel=new AtomicBoolean();
        WeakReference<MissingLinkHdDialog> viewer=new WeakReference<>(null);
        volatile String stage="Preparing download";
        volatile int done,total; volatile long received,bytes;
        volatile boolean finished; volatile String error;
        void publish() { UI.post(() -> {MissingLinkHdDialog view=viewer.get();if(view!=null)view.render();}); }
    }
    private final Activity activity;
    private final Job job;
    private final AlertDialog dialog;
    private final TextView message;
    private final ProgressBar progress;
    private MissingLinkHdDialog(Activity activity,Job job) {
        this.activity=activity;this.job=job;
        int pad=(int)(20*activity.getResources().getDisplayMetrics().density);
        LinearLayout layout=new LinearLayout(activity);layout.setOrientation(LinearLayout.VERTICAL);layout.setPadding(pad,pad,pad,pad);
        message=new TextView(activity);layout.addView(message);
        progress=new ProgressBar(activity,null,android.R.attr.progressBarStyleHorizontal);progress.setMax(1000);layout.addView(progress);
        dialog=new AlertDialog.Builder(activity).setTitle(job.basePack ? "OoT Reloaded HD" : "Missing Link HD textures").setView(layout)
            .setNegativeButton("Cancel",null).setCancelable(false).create();
        job.viewer=new WeakReference<>(this);
        dialog.setOnDismissListener(d -> {if(job.viewer.get()==this)job.viewer.clear();});
        dialog.show();dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setOnClickListener(v -> {
            if(job.finished)dialog.dismiss();else {job.cancel.set(true);message.setText("Cancelling…");dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setEnabled(false);}
        });
        render();
    }
    private void render() {
        if(activity.isFinishing() || activity.isDestroyed()){dialog.dismiss();return;}
        if(job.finished) {
            progress.setIndeterminate(false);progress.setProgress(job.error==null?1000:0);
            message.setText(job.error == null
                ? "Installed. Save your game, then close and reopen Unbound to load the textures."
                : job.error + "\n\nRetry from Missing Link → HD Textures.");
            dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setText("Done");dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setEnabled(true);return;
        }
        if(job.cancel.get())return;
        boolean downloading=job.basePack || job.stage.equals("Downloading artwork");
        long current=downloading?job.received:job.done,max=downloading?job.bytes:job.total;
        progress.setIndeterminate(max<=0);if(max>0)progress.setProgress((int)Math.min(1000,current*1000/max));
        if (job.basePack) {
            message.setText(job.stage + (max > 0 ? String.format(Locale.ROOT, "\n%.1f / %.1f MB", current/1e6, max/1e6) : ""));
            return;
        }
        message.setText(job.stage+"\n"+(downloading?String.format(Locale.ROOT,"%.1f / %.1f MB · %d / %d images",job.received/1048576.0,job.bytes/1048576.0,job.done,job.total):job.done+" / "+job.total+" textures"));
    }
    static void showReloaded(Activity activity, File root) {
        if (active != null && !active.finished) { new MissingLinkHdDialog(activity, active); return; }
        if (OotReloaded.present(root)) {
            new AlertDialog.Builder(activity).setTitle("OoT Reloaded HD").setMessage("Installed. Reopen Unbound to load the pack.")
                .setPositiveButton("Done", null).show();
            return;
        }
        new AlertDialog.Builder(activity).setTitle("Install OoT Reloaded HD?")
            .setMessage("Download 626 MB from GhostlyDark’s GitHub. Allow 4.8 GB free for installation. The installed pack uses 4.1 GB.\n\nIf you already use OoT Reloaded in a shared folder, you can skip this download.")
            .setNegativeButton("Cancel", null).setPositiveButton("Install", (d,w) -> start(activity, root, null)).show();
    }
    static void show(Activity activity,File root,MissingLinkHd.Plan plan) {
        if(active!=null && !active.finished){new MissingLinkHdDialog(activity,active);return;}
        if(!MissingLinkHd.installed(root,plan).isEmpty()) {
            new AlertDialog.Builder(activity).setTitle("Missing Link HD textures")
                .setMessage("The compatibility pack is already installed and verified. It loads automatically when Unbound opens. Your other graphics mods keep their priority.")
                .setPositiveButton("Done",null).show();
            return;
        }
        new AlertDialog.Builder(activity).setTitle("Download Missing Link HD textures?")
            .setMessage(String.format(Locale.ROOT,
                "Download %.0f MB of artwork directly from GhostlyDark’s OoT Reloaded GitHub and build the compatibility pack on this device.\n\nWi-Fi is recommended. Allow up to %.0f MB of free space while building. Your existing graphics mods and saves will be preserved. No restart happens automatically.",
                plan.downloadBytes/1048576.0,Math.ceil(plan.requiredSpace/1048576.0)))
            .setNegativeButton("Cancel",null).setPositiveButton("Install",(d,w)->start(activity,root,plan)).show();
    }
    private static void start(Activity activity,File root,MissingLinkHd.Plan plan) {
        Job job=new Job(plan == null);active=job;new MissingLinkHdDialog(activity,job);
        new Thread(() -> {
            try {
                MissingLinkHd.Progress progress = (stage,done,total,received,bytes)->{
                    job.stage=stage;job.done=done;job.total=total;job.received=received;job.bytes=bytes;job.publish();
                };
                if (job.basePack) OotReloaded.install(root, job.cancel, progress);
                else MissingLinkHd.build(root,plan,job.cancel,progress,MissingLinkHd.HTTPS);
            } catch(MissingLinkHd.Cancelled e){job.error="Download cancelled.";}
              catch(IOException e){job.error="Couldn’t build the texture pack: "+e.getMessage();}
              catch(OutOfMemoryError e){job.error="Not enough memory to convert the artwork. Close other apps and retry.";}
              catch(RuntimeException e){android.util.Log.e("MissingLinkHd","Texture import failed",e);job.error="The texture import failed. Please retry.";}
            finally {job.finished=true;job.publish();}
        },"HD-texture-import").start();
    }
    private MissingLinkHdDialog(){throw new AssertionError();}
}
