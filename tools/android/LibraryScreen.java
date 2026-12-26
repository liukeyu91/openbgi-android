/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * LibraryScreen.java - native library, About and its usage guide.
 */
package org.openbgi.port;

import android.content.Context;
import android.graphics.*;
import android.os.Bundle;
import android.text.*;
import android.util.LruCache;
import android.view.*;
import android.view.inputmethod.*;
import android.widget.*;
import java.io.File;
import java.text.Collator;
import java.util.*;
import java.util.concurrent.*;

final class LibraryScreen extends LinearLayout {
    static final class Entry {
        final File dir, cover;
        final String title, meta, compatibility, coverKey;
        final long played;

        Entry(File dir, String title, String meta, String compatibility) {
            this.dir = dir;
            this.title = title;
            this.meta = meta;
            this.compatibility = compatibility;
            played = new File(dir, ".openbgi/last-played.txt").lastModified();
            cover = new File(dir, ".openbgi/cover.jpg");
            coverKey = cover.isFile() ? cover.getPath() + ":" + cover.lastModified() : null;
        }
    }

    private final LauncherActivity host;
    private final LinearLayout library, header, searchBar, filters;
    private final GridView grid;
    private final ImageView illustration;
    private final EditText query;
    private final TextView count, emptyTitle, emptyBody;
    private final Button ordering, wideAdd, first;
    private final ImageView add;
    private int columns = 1;
    private boolean wide;
    private final Catalog catalog = new Catalog();
    private static final int[] COVERS = {R.drawable.cover_sea, R.drawable.cover_dusk,
        R.drawable.cover_hills, R.drawable.cover_orbit, R.drawable.cover_snow};
    private final List<Entry> visible = new ArrayList<>();
    private List<Entry> entries = Collections.emptyList();
    private ScrollView detail;
    private String page = "library";
    private boolean byName, busy;
    private final ExecutorService loader = Executors.newSingleThreadExecutor();
    private final LruCache<String,Bitmap> covers = new LruCache<String,Bitmap>(8*1024*1024) {
        @Override protected int sizeOf(String key, Bitmap bitmap) { return bitmap.getByteCount(); }
    };

    private int dp(int value) { return Ui.dp(host,value); }
    private String label(int id) { return host.getString(id); }
    private static LayoutParams fill() { return new LayoutParams(0,-2,1); }

    LibraryScreen(LauncherActivity activity, Bundle state) {
        super(activity);
        host = activity;
        setOrientation(VERTICAL);
        setBackgroundColor(Ui.BG);
        library = Ui.column(host);
        addView(library,new LayoutParams(-1,-1));
        header = Ui.row(host);
        header.setPadding(dp(20),dp(8),dp(8),dp(6));
        ImageView mark = new ImageView(host);
        mark.setImageResource(R.drawable.ic_launcher);
        header.addView(mark,new LayoutParams(dp(34),dp(34)));
        TextView brand = Ui.text(host,"OpenBGI",22,Ui.INK,true);
        brand.setPadding(dp(10),0,0,0);
        brand.setSingleLine();
        brand.setEllipsize(TextUtils.TruncateAt.END);
        header.addView(brand,fill());
        wideAdd = Ui.button(host,label(R.string.add_game),false,host::addGame);
        Ui.leading(wideAdd,"plus");
        wideAdd.setVisibility(GONE);
        header.addView(wideAdd);
        add = Ui.iconButton(host,"plus",label(R.string.add_game),host::addGame);
        add.setBackground(new android.graphics.drawable.InsetDrawable(Ui.touch(host,Ui.TINT,22),dp(4)));
        add.setPadding(dp(12),dp(12),dp(12),dp(12));
        add.setColorFilter(Ui.DARK);
        header.addView(add);
        header.addView(Ui.iconButton(host,"search",label(R.string.search_games),() -> search(true)));
        header.addView(Ui.iconButton(host,"info",label(R.string.about),() -> navigate("about")));
        library.addView(header);

        searchBar = Ui.row(host);
        searchBar.setBackground(Ui.shape(host,Ui.SURFACE,30));
        searchBar.addView(Ui.iconButton(host,"back",label(R.string.library),() -> search(false)));
        query = new EditText(host);
        query.setSingleLine();
        query.setTextSize(16);
        query.setTextColor(Ui.INK);
        query.setHintTextColor(Ui.MUTED);
        query.setHint(R.string.search_games);
        query.setBackground(null);
        query.setImeOptions(EditorInfo.IME_ACTION_SEARCH);
        query.setOnEditorActionListener((v,id,e) -> {
            if (id != EditorInfo.IME_ACTION_SEARCH && id != EditorInfo.IME_NULL) return false;
            hideKeyboard();
            return true;
        });
        searchBar.addView(query,fill());
        searchBar.addView(Ui.iconButton(host,"close",label(R.string.cancel),() -> query.setText("")));
        LayoutParams searchSize = new LayoutParams(-1,dp(52));
        searchSize.setMargins(dp(12),dp(8),dp(12),dp(2));
        library.addView(searchBar,searchSize);
        searchBar.setVisibility(GONE);

        filters = Ui.row(host);
        filters.setPadding(dp(20),dp(6),dp(10),dp(8));
        TextView title = Ui.heading(host,label(R.string.library));
        title.setTextSize(26);
        filters.addView(title);
        count = Ui.text(host,"",14,Ui.MUTED,false);
        filters.addView(count);
        count.setPadding(dp(9),dp(2),dp(9),dp(2));
        count.setBackground(Ui.shape(host,Ui.SURFACE,16));
        count.setTextColor(Ui.DARK);
        ((LayoutParams)count.getLayoutParams()).leftMargin = dp(10);
        filters.addView(new View(host),new LayoutParams(0,1,1));
        ordering = Ui.button(host,"",false,() -> { byName = !byName; refresh(); gridToTop(); });
        ordering.setBackground(Ui.touch(host,Color.TRANSPARENT,24));
        ordering.setTextColor(Ui.ACCENT);
        ordering.setPadding(dp(12),0,dp(12),0);
        Ui.leading(ordering,"sort");
        filters.addView(ordering);
        library.addView(filters);

        FrameLayout content = new FrameLayout(host);
        library.addView(content,new LayoutParams(-1,0,1));
        grid = new GridView(host);
        grid.setNumColumns(1);
        grid.setPadding(dp(16),dp(2),dp(16),dp(16));
        grid.setClipToPadding(false);
        grid.setHorizontalSpacing(dp(12));
        grid.setVerticalSpacing(dp(10));
        grid.setSelector(new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
        grid.setAdapter(catalog);
        content.addView(grid);

        ScrollView emptyScroll = new ScrollView(host);
        emptyScroll.setFillViewport(true);
        LinearLayout empty = Ui.column(host);
        empty.setGravity(Gravity.CENTER);
        empty.setPadding(dp(24),dp(12),dp(24),dp(36));
        illustration = new ImageView(host);
        illustration.setImageResource(R.drawable.empty_library);
        empty.addView(illustration,new LayoutParams(dp(204),dp(144)));
        Ui.space(empty,18);
        emptyTitle = Ui.text(host,"",23,Ui.INK,true);
        emptyTitle.setGravity(Gravity.CENTER);
        empty.addView(emptyTitle);
        Ui.space(empty,6);
        emptyBody = Ui.text(host,"",15,Ui.MUTED,false);
        emptyBody.setGravity(Gravity.CENTER);
        empty.addView(emptyBody);
        Ui.space(empty,24);
        first = Ui.button(host,label(R.string.add_game),true,host::addGame);
        Ui.leading(first,"plus");
        empty.addView(first,new LayoutParams(-2,-2));
        emptyScroll.addView(empty);
        content.addView(emptyScroll);
        grid.setEmptyView(emptyScroll);

        if (state != null) {
            byName = state.getBoolean("byName");
            query.setText(state.getString("search",""));
            if (state.getBoolean("searchOpen") || query.length()>0) {
                header.setVisibility(GONE);
                searchBar.setVisibility(VISIBLE);
            }
            navigate(state.getString("page","library"));
        }
        query.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s,int start,int count,int after) {}
            public void onTextChanged(CharSequence s,int start,int before,int count) {}
            public void afterTextChanged(Editable text) { refresh(); gridToTop(); }
        });
    }

    void save(Bundle state) {
        state.putString("page",page);
        state.putBoolean("byName",byName);
        state.putString("search",query.getText().toString());
        state.putBoolean("searchOpen",searchBar.getVisibility()==VISIBLE);
    }

    @Override protected void onMeasure(int widthSpec,int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec);
        boolean shortWindow = MeasureSpec.getSize(heightSpec) < dp(480);
        illustration.getLayoutParams().height = dp(shortWindow ? 64 : 144);
        int next = Math.max(1,width/dp(352));
        if (next != columns) {
            columns = next;
            grid.setNumColumns(columns);
        }
        boolean expanded = width >= dp(600);
        if (wide != expanded) {
            wide = expanded;
            updateAddButtons();
        }
        if (detail != null) {
            int margin = Math.max(dp(16),(width-dp(620))/2);
            detail.getChildAt(0).setPadding(margin,dp(8),margin,dp(28));
        }
        super.onMeasure(widthSpec,heightSpec);
    }

    private void updateAddButtons() {
        boolean show = !entries.isEmpty() && searchBar.getVisibility() != VISIBLE;
        add.setVisibility(show && !wide ? VISIBLE : GONE);
        wideAdd.setVisibility(show && wide ? VISIBLE : GONE);
        for (View button : new View[]{first,add,wideAdd}) {
            button.setEnabled(!busy);
            button.setAlpha(busy ? .5f : 1f);
        }
    }

    private void gridToTop() { grid.setSelection(0); }

    private void hideKeyboard() {
        host.getSystemService(InputMethodManager.class).hideSoftInputFromWindow(query.getWindowToken(),0);
        query.clearFocus();
    }

    private void search(boolean open) {
        header.setVisibility(open ? GONE : VISIBLE);
        searchBar.setVisibility(open ? VISIBLE : GONE);
        if (open) {
            query.requestFocus();
            query.post(() -> host.getSystemService(InputMethodManager.class).showSoftInput(query,0));
            refresh();
        } else {
            hideKeyboard();
            query.setText("");
        }
    }

    boolean back() {
        if (page.equals("guide")) navigate("about");
        else if (page.equals("about")) navigate("library");
        else if (searchBar.getVisibility()==VISIBLE) search(false);
        else return false;
        return true;
    }

    void update(List<Entry> games, boolean importing) {
        entries = games;
        busy = importing;
        refresh();
    }

    private void refresh() {
        Locale locale = getResources().getConfiguration().getLocales().get(0);
        String needle = query.getText().toString().trim().toLowerCase(locale);
        visible.clear();
        for (Entry game : entries)
            if (game.title.toLowerCase(locale).contains(needle)) visible.add(game);
        Collator collator = Collator.getInstance(locale);
        visible.sort((a,b) -> {
            int result = byName ? 0 : Long.compare(b.played,a.played);
            return result == 0 ? collator.compare(a.title,b.title) : result;
        });
        boolean none = entries.isEmpty();
        filters.setVisibility(none ? GONE : VISIBLE);
        ordering.setText(byName ? R.string.sort_name : R.string.sort_recent);
        count.setText(String.valueOf(visible.size()));
        count.setContentDescription(host.getString(R.string.game_count,visible.size()));
        first.setVisibility(none ? VISIBLE : GONE);
        updateAddButtons();
        emptyTitle.setText(none ? label(R.string.empty_library) : host.getString(R.string.no_matches,query.getText().toString().trim()));
        emptyBody.setText(none ? label(R.string.empty_library_body) : "");
        catalog.notifyDataSetChanged();
    }

    private final class Catalog extends BaseAdapter {
        public int getCount() { return visible.size(); }
        public Entry getItem(int at) { return visible.get(at); }
        public long getItemId(int at) { return at; }
        public View getView(int at, View recycled, ViewGroup parent) {
            Tile tile = recycled == null ? new Tile() : (Tile)recycled;
            Entry entry = getItem(at);
            tile.bind(entry,at == 0 && !byName && query.length()==0 && entry.played>0);
            return tile;
        }
    }

    private final class Tile extends LinearLayout {
        final ImageView art, more;
        final TextView name, meta, compat, recent;
        Entry entry;
        Future<?> load;

        Tile() {
            super(host);
            setGravity(Gravity.CENTER_VERTICAL);
            setPadding(dp(12),dp(12),dp(4),dp(12));
            setFocusable(true);
            art = new ImageView(host);
            art.setScaleType(ImageView.ScaleType.CENTER_CROP);
            art.setBackground(Ui.shape(host,Ui.SURFACE,14));
            art.setClipToOutline(true);
            addView(art,new LayoutParams(dp(74),dp(86)));
            LinearLayout labels = Ui.column(host);
            labels.setPadding(dp(14),0,0,0);
            recent = Ui.text(host,label(R.string.last_played),12,Ui.ACCENT,true);
            name = Ui.text(host,"",17,Ui.INK,true);
            meta = Ui.text(host,"",13,Ui.MUTED,false);
            compat = Ui.text(host,"",12,Ui.MUTED,false);
            for (TextView line : new TextView[]{recent,name,meta,compat}) {
                line.setMaxLines(line==name ? 2 : 1);
                line.setEllipsize(TextUtils.TruncateAt.END);
                labels.addView(line);
            }
            addView(labels,fill());
            more = Ui.iconButton(host,"more","",() -> host.gameMenu(entry.dir,entry.title));
            addView(more);
            setOnClickListener(v -> host.play(entry.dir));
            setOnLongClickListener(v -> more.performClick());
        }

        void bind(Entry game, boolean latest) {
            entry = game;
            setBackground(Ui.touch(host,latest ? Ui.SURFACE : Ui.PAPER,20));
            setEnabled(!busy);
            more.setEnabled(!busy);
            name.setText(game.title);
            name.setContentDescription(host.getString(R.string.play_title,game.title));
            more.setContentDescription(host.getString(R.string.manage_title,game.title));
            meta.setText(game.meta);
            compat.setText(game.compatibility);
            recent.setVisibility(latest ? VISIBLE : GONE);
            // GridView advances each row by the last cell's height.
            setMinimumHeight(columns == 1 ? 0 : dp(30) + name.getLineHeight()*2 +
                meta.getLineHeight() + compat.getLineHeight() + recent.getLineHeight());
            if (load != null) load.cancel(false);
            Bitmap bitmap = game.coverKey == null ? null : covers.get(game.coverKey);
            if (bitmap != null) art.setImageBitmap(bitmap);
            else {
                art.setImageResource(COVERS[Math.floorMod(game.title.hashCode(),COVERS.length)]);
                if (game.coverKey != null) load = loader.submit(() -> {
                    BitmapFactory.Options options = new BitmapFactory.Options();
                    options.inSampleSize = 2;
                    Bitmap image = BitmapFactory.decodeFile(game.cover.getPath(),options);
                    if (image == null) return;
                    covers.put(game.coverKey,image);
                    art.post(() -> { if (entry == game) art.setImageBitmap(image); });
                });
            }
        }
    }

    private void navigate(String target) {
        page = target;
        if (detail != null) { removeView(detail); detail = null; }
        library.setVisibility(page.equals("library") ? VISIBLE : GONE);
        if (page.equals("library")) return;
        boolean guide = page.equals("guide");
        detail = new ScrollView(host);
        LinearLayout body = Ui.column(host);
        LinearLayout bar = Ui.row(host);
        bar.addView(Ui.iconButton(host,"back",label(guide ? R.string.about : R.string.library),this::back));
        TextView title = Ui.heading(host,label(guide ? R.string.guide : R.string.about));
        title.setTextSize(22);
        bar.addView(title,fill());
        body.addView(bar);
        Ui.space(body,16);
        if (guide) guide(body); else about(body);
        detail.addView(body);
        addView(detail,new LayoutParams(-1,-1));
        detail.setAccessibilityPaneTitle(title.getText());
    }

    private void about(LinearLayout body) {
        ImageView icon = new ImageView(host);
        icon.setImageResource(R.drawable.ic_launcher);
        LayoutParams logo = new LayoutParams(dp(72),dp(72));
        logo.gravity = Gravity.CENTER_HORIZONTAL;
        body.addView(icon,logo);
        Ui.space(body,12);
        for (TextView line : new TextView[]{
            Ui.text(host,"OpenBGI",25,Ui.INK,true),
            Ui.text(host,host.getString(R.string.app_version,host.versionName()),14,Ui.MUTED,false),
            Ui.text(host,label(R.string.tagline),14,Ui.MUTED,false)}) {
            line.setGravity(Gravity.CENTER);
            body.addView(line,new LayoutParams(-1,-2));
        }
        Ui.space(body,24);
        LinearLayout actions = Ui.column(host);
        actions.setBackground(Ui.shape(host,Ui.PAPER,22));
        LinearLayout usage = Ui.action(host,"guide",label(R.string.guide),Ui.INK,() -> navigate("guide"));
        usage.addView(Ui.glyph(host,"next",Ui.MUTED,20));
        actions.addView(usage);
        actions.addView(Ui.action(host,"language",label(R.string.app_language_button),Ui.INK,host::showLanguagePicker));
        actions.addView(Ui.action(host,"download",label(R.string.export_runtime_logs),Ui.INK,host::exportLogs));
        actions.addView(Ui.action(host,"source",label(R.string.source_code),Ui.INK,host::openSource));
        body.addView(actions);
        Ui.space(body,20);
        TextView foot = Ui.text(host,label(R.string.about_compat)+"\nGPL-2.0",13,Ui.MUTED,false);
        foot.setGravity(Gravity.CENTER);
        body.addView(foot,new LayoutParams(-1,-2));
    }

    private void guide(LinearLayout body) {
        boolean direct = GameStorage.directAvailable(host);
        chapter(body,R.string.add_game,direct ? R.string.guide_add : R.string.guide_add_saf);
        if (direct) {
            chapter(body,R.string.add_image,R.string.guide_image);
            chapter(body,R.string.add_zip,R.string.guide_zip);
        }
        chapter(body,R.string.text_encoding,R.string.guide_encoding);
        chapter(body,R.string.guide_controls_title,R.string.guide_controls);
        chapter(body,R.string.guide_saves_title,R.string.guide_saves);
    }

    private void chapter(LinearLayout body, int heading, int description) {
        LinearLayout block = Ui.column(host);
        block.setBackground(Ui.shape(host,Ui.PAPER,20));
        block.setPadding(dp(18),dp(16),dp(18),dp(16));
        TextView title = Ui.text(host,label(heading),17,Ui.ACCENT,true);
        title.setAccessibilityHeading(true);
        block.addView(title);
        Ui.space(block,6);
        block.addView(Ui.text(host,label(description),15,Ui.INK,false));
        body.addView(block);
        Ui.space(body,10);
    }

    void closeScreen() { loader.shutdownNow(); }
}
