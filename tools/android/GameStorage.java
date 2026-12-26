/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;
import android.Manifest;
import android.app.*;
import android.content.*;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.*;
import android.os.storage.*;
import android.provider.Settings;
import android.widget.*;
import android.view.*;
import java.io.*;
import java.util.*;
import java.util.function.Consumer;

/** Direct native file access, without staging a second copy of the game. */
final class GameStorage {
    static final int REQUEST=6;
    static boolean directAvailable(Context context){
        return !context.getPackageName().equals("org.openbgi.saf");
    }
    static boolean granted(Activity activity){
        return directAvailable(activity) && (Build.VERSION.SDK_INT>=30?Environment.isExternalStorageManager():
            activity.checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)==PackageManager.PERMISSION_GRANTED);
    }
    static void request(Activity activity){
        if(Build.VERSION.SDK_INT>=30){
            try{activity.startActivityForResult(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                Uri.parse("package:"+activity.getPackageName())),REQUEST);}
            catch(ActivityNotFoundException unavailable){activity.startActivityForResult(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION),REQUEST);}
        }else activity.requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE},REQUEST);
    }
    private static List<File> volumes(Activity activity){
        LinkedHashSet<File> roots=new LinkedHashSet<>();roots.add(Environment.getExternalStorageDirectory());
        if(Build.VERSION.SDK_INT>=30){
            StorageManager manager=(StorageManager)activity.getSystemService(Context.STORAGE_SERVICE);
            if(manager!=null)for(StorageVolume volume:manager.getStorageVolumes())if(volume.getDirectory()!=null)roots.add(volume.getDirectory());
        }else for(File path:activity.getExternalFilesDirs(null))if(path!=null){
            int at=path.getPath().indexOf("/Android/");if(at>0)roots.add(new File(path.getPath().substring(0,at)));
        }
        List<File> result=new ArrayList<>();for(File root:roots)if(root.isDirectory()&&root.canRead())result.add(root);return result;
    }
    static void choose(Activity activity, Consumer<File> selected) {
        chooseContainer(activity,null,selected);
    }

    // Folders confirm the current directory. Containers open a matching file in place.
    static void chooseContainer(Activity activity, ContainerGame.Kind kind, Consumer<File> selected) {
        List<File> roots = volumes(activity);
        if (roots.isEmpty()) {
            Toast.makeText(activity,R.string.storage_missing,Toast.LENGTH_LONG).show();
            return;
        }
        new Picker(activity,roots,kind,selected).show();
    }

    private static final class Picker extends Dialog {
        private final Activity a;
        private final boolean folder, zip;
        private final Consumer<File> selected;
        private final List<File> roots, entries = new ArrayList<>();
        private File current, boundary;
        private final TextView path;
        private final ImageView up;
        private final ListView list;

        Picker(Activity activity, List<File> roots, ContainerGame.Kind kind, Consumer<File> selected) {
            super(activity);
            a = activity;
            this.roots = roots;
            this.selected = selected;
            folder = kind == null;
            zip = kind == ContainerGame.Kind.ZIP;
            boundary = roots.get(0);
            requestWindowFeature(Window.FEATURE_NO_TITLE);
            LinearLayout body = Ui.column(a);
            body.setBackground(Ui.shape(a,Ui.BG,28));
            body.setPadding(dp(16),dp(10),dp(16),dp(16));
            LinearLayout header = Ui.row(a);
            int title = folder ? R.string.choose_folder : zip ? R.string.choose_zip : R.string.choose_image;
            TextView heading = Ui.text(a,a.getString(title),20,Ui.INK,true);
            heading.setAccessibilityHeading(true);
            header.addView(heading,new LinearLayout.LayoutParams(0,-2,1));
            header.addView(Ui.iconButton(a,"close",a.getString(R.string.cancel),this::dismiss));
            body.addView(header);
            int hint = folder ? R.string.storage_help : zip ? R.string.zip_help : R.string.image_help;
            body.addView(Ui.text(a,a.getString(hint),13,Ui.MUTED,false));
            Ui.space(body,12);
            LinearLayout navigation = Ui.row(a);
            navigation.setBackground(Ui.shape(a,Ui.SURFACE,18));
            up = Ui.iconButton(a,"back",a.getString(R.string.parent_folder),() -> browse(current.getParentFile()));
            navigation.addView(up);
            path = Ui.text(a,"",14,Ui.INK,true);
            path.setSingleLine();
            path.setEllipsize(android.text.TextUtils.TruncateAt.START);
            path.setHorizontallyScrolling(false);
            navigation.addView(path,new LinearLayout.LayoutParams(0,-2,1));
            navigation.addView(Ui.iconButton(a,"folder",a.getString(R.string.storage_location),this::storage));
            body.addView(navigation);
            Ui.space(body,8);
            list = new ListView(a);
            list.setDivider(null);
            list.setAdapter(new BaseAdapter() {
                public int getCount() { return entries.size(); }
                public File getItem(int pos) { return entries.get(pos); }
                public long getItemId(int pos) { return pos; }
                public View getView(int pos,View convert,ViewGroup parent) {
                    File entry = getItem(pos);
                    boolean directory = entry.isDirectory();
                    TextView row = convert == null ? Ui.text(a,"",15,Ui.INK,false) : (TextView)convert;
                    row.setMinHeight(dp(56));
                    row.setGravity(Gravity.CENTER_VERTICAL);
                    row.setPadding(dp(10),dp(8),dp(10),dp(8));
                    row.setText(entry.getName() + (directory ? "" : "   ·   " + entry.length()/(1024*1024) + " MB"));
                    Ui.Icon icon = new Ui.Icon(directory ? "folder" : zip ? "zip" : "disc",Ui.ACCENT);
                    icon.setBounds(0,0,dp(23),dp(23));
                    row.setCompoundDrawablesRelative(icon,null,null,null);
                    row.setCompoundDrawablePadding(dp(16));
                    return row;
                }
            });
            list.setOnItemClickListener((parent,view,pos,id) -> {
                File entry = entries.get(pos);
                if (entry.isDirectory()) browse(entry);
                else accept(entry);
            });
            body.addView(list,new LinearLayout.LayoutParams(-1,0,1));
            if (folder) {
                Ui.space(body,8);
                body.addView(Ui.button(a,a.getString(R.string.use_folder),true,() -> accept(current)),
                    new LinearLayout.LayoutParams(-1,-2));
            }
            setContentView(body);
            Ui.sizePanel(a,getWindow());
            browse(boundary);
        }

        private int dp(int size) { return Ui.dp(a,size); }

        private void storage() {
            Ui.Sheet locations = new Ui.Sheet(a,a.getString(R.string.storage_location));
            for (File root : roots) locations.add("folder",root.getPath(),() -> {
                boundary = root;
                browse(root);
            });
            locations.show();
        }

        private void browse(File dir) {
            current = dir;
            path.setText(dir.getPath());
            up.setEnabled(!dir.equals(boundary));
            up.setAlpha(up.isEnabled() ? 1f : .35f);
            entries.clear();
            File[] files = dir.listFiles();
            if (files != null) for (File file : files) {
                if (file.isDirectory() || (!folder && file.isFile() && container(file.getName(),zip))) entries.add(file);
            }
            entries.sort(Comparator.comparing(File::isDirectory).reversed()
                .thenComparing(File::getName,String.CASE_INSENSITIVE_ORDER));
            ((BaseAdapter)list.getAdapter()).notifyDataSetChanged();
            list.setSelection(0);
        }

        private void accept(File entry) {
            try {
                File source = folder ? DirectGame.validate(entry) : ContainerGame.validate(entry);
                dismiss();
                selected.accept(source);
            } catch (IOException error) {
                Toast.makeText(a,error.getMessage(),Toast.LENGTH_LONG).show();
            }
        }
    }

    private static boolean container(String name,boolean zip){
        String lower=name.toLowerCase(java.util.Locale.ROOT);
        if(zip)return lower.endsWith(".zip");
        return lower.endsWith(".iso")||lower.endsWith(".img")||lower.endsWith(".udf");
    }
}
