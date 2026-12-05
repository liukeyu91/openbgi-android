/* This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "disc_internal.h"

struct VolList
{
	VolEntry_t* entries;
	uint32_t count, capacity;
};

static VolList_t gDisc;
static FILE* gDiscFile;
static char gDiscRoot[VOL_NAME_MAX];
static char gDiscPath[PATH_MAX];	// the image file the mounted list came from

enum { ZIP_CACHE_BYTES = 64 * 1024 * 1024, ZIP_CACHE_ENTRIES = 4 };
enum { ZIP_PREDICT_BYTES = 16 * 1024 * 1024, ZIP_TRANSITIONS = 8 };
typedef enum ZipLoad { ZIP_OPEN, ZIP_PREPARE, ZIP_PREDICT } ZipLoad_t;

struct DiscInflated
{
	DiscInflated_t* next;
	uint64_t id, offset, compressedSize;
	uint32_t size, crc;
	unsigned refs;
	int ready, used;
	int fd;
	ZipLoad_t load;
	uint8_t* data;
};

static pthread_mutex_t gZipLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gZipReady = PTHREAD_COND_INITIALIZER;
static DiscInflated_t* gZipEntries;
static uint64_t gZipNextId;
static size_t gZipBytes;
static unsigned gZipCount;
static struct stat gZipVersion;
static int gZipVersionKnown;
static unsigned gZipWorkers, gZipDemandWorkers;
static struct
{
	uint64_t opened, cacheHits, synchronous, prepared, predicted, predictionHits, inflatedBytes, peakCacheBytes;
} gZipStats;
static struct ZipTransition
{
	uint64_t from;
	VolEntry_t to;
	unsigned observations;
} gZipTransitions[ZIP_TRANSITIONS];
static uint64_t gZipPrevious;
static int gZipHasPrevious;
static unsigned gZipNextTransition;

static void ClearZipHistory(void)
{
	memset(gZipTransitions, 0, sizeof gZipTransitions);
	gZipHasPrevious = 0;
	gZipNextTransition = 0;
}

static void ReleaseInflated(DiscInflated_t* member)
{
	if(--member->refs == 0)
	{
		free(member->data);
		free(member);
	}
}

static void DropCached(DiscInflated_t** link)
{
	DiscInflated_t* member = *link;
	*link = member->next;
	gZipBytes -= (size_t)member->size + 1;
	--gZipCount;
	ReleaseInflated(member);
}

static void ClearZipCache(void)
{
	while(gZipEntries)
		DropCached(&gZipEntries);
	ClearZipHistory();
}

void OsPosix_ClearDiscCache(void)
{
	pthread_mutex_lock(&gZipLock);
	ClearZipCache();
	pthread_mutex_unlock(&gZipLock);
}

static int SameZipVersion(const struct stat* a, const struct stat* b)
{
	return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
		a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
		a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static int MakeZipRoom(size_t bytes)
{
	while(gZipCount >= ZIP_CACHE_ENTRIES || bytes > ZIP_CACHE_BYTES - gZipBytes)
	{
		DiscInflated_t **oldest = NULL, **unusedPrediction = NULL;
		for(DiscInflated_t** link = &gZipEntries; *link; link = &(*link)->next)
			if((*link)->refs == 1)
			{
				oldest = link;
				if((*link)->load == ZIP_PREDICT && !(*link)->used)
					unusedPrediction = link;
			}
		if(!oldest)
			return 0;
		DropCached(unusedPrediction ? unusedPrediction : oldest);
	}
	return 1;
}

static int HasUnusedPrediction(void)
{
	for(DiscInflated_t* member = gZipEntries; member; member = member->next)
		if(member->load == ZIP_PREDICT && !member->used)
			return 1;
	return 0;
}

static DiscInflated_t* FindInflated(const VolEntry_t* entry)
{
	for(DiscInflated_t** link = &gZipEntries; *link; link = &(*link)->next)
	{
		DiscInflated_t* member = *link;
		if(member->offset != entry->data || member->size != entry->size ||
			member->compressedSize != entry->csize || member->crc != entry->check)
			continue;
		*link = member->next;
		member->next = gZipEntries;
		gZipEntries = member;
		return member;
	}
	return NULL;
}

static int PredictNext(const VolEntry_t* demand, VolEntry_t* next)
{
	struct ZipTransition* previous = NULL;
	int known = 0;
	for(unsigned i = 0; i < ZIP_TRANSITIONS; ++i)
	{
		struct ZipTransition* transition = &gZipTransitions[i];
		if(!transition->observations)
			continue;
		if(transition->from == gZipPrevious)
			previous = transition;
		if(transition->from == demand->data && transition->observations >= 2)
		{
			*next = transition->to;
			known = 1;
		}
	}
	if(gZipHasPrevious && gZipPrevious != demand->data)
	{
		if(!previous)
			previous = &gZipTransitions[gZipNextTransition++ % ZIP_TRANSITIONS];
		unsigned repeated = previous->observations && previous->from == gZipPrevious &&
			previous->to.data == demand->data;
		*previous = (struct ZipTransition){.from = gZipPrevious, .to = *demand,
			.observations = repeated ? 2 : 1};
		previous->to.path = NULL;
	}
	gZipPrevious = demand->data;
	gZipHasPrevious = 1;
	return known;
}

static void Inflate(DiscInflated_t* member)
{
	VolEntry_t entry = {.data = member->offset, .size = member->size,
		.csize = member->compressedSize, .check = member->crc, .method = 8, .readable = 1};
	FILE* stream = fdopen(member->fd, "rb");
	size_t size = 0;
	uint8_t* data = stream ? Zip_EntryBytes(stream, &entry, &size) : NULL;
	if(stream)
		fclose(stream);
	else
		close(member->fd);

	pthread_mutex_lock(&gZipLock);
	member->data = data;
	member->ready = 1;
	if(data)
		gZipStats.inflatedBytes += size;
	if(!data)
		for(DiscInflated_t** link = &gZipEntries; *link; link = &(*link)->next)
			if(*link == member)
			{
				DropCached(link);
				break;
			}
	pthread_cond_broadcast(&gZipReady);
	pthread_mutex_unlock(&gZipLock);
}

static void* InflateWorker(void* arg)
{
	DiscInflated_t* member = arg;
	Inflate(member);
	pthread_mutex_lock(&gZipLock);
	--gZipWorkers;
	if(member->load == ZIP_PREPARE)
		--gZipDemandWorkers;
	ReleaseInflated(member);
	pthread_cond_broadcast(&gZipReady);
	pthread_mutex_unlock(&gZipLock);
	return NULL;
}

static int StartInflateWorker(DiscInflated_t* member)
{
	pthread_attr_t attr;
	if(pthread_attr_init(&attr))
		return 0;
	pthread_t worker;
	int started = !pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) &&
		!pthread_create(&worker, &attr, InflateWorker, member);
	pthread_attr_destroy(&attr);
	if(started)
	{
		++gZipWorkers;
		if(member->load == ZIP_PREPARE)
			++gZipDemandWorkers;
		++member->refs;
	}
	return started;
}

static DiscInflated_t* OpenInflated(const VolEntry_t* entry, ZipLoad_t load)
{
	pthread_mutex_lock(&gZipLock);
	int source = gDiscFile ? fileno(gDiscFile) : -1;
	struct stat st;
	int current = source >= 0 && fstat(source, &st) == 0;
	if(!current || !gZipVersionKnown || !SameZipVersion(&gZipVersion, &st))
	{
		ClearZipCache();
		gZipVersionKnown = current;
		if(current)
			gZipVersion = st;
	}
	DiscInflated_t* member = FindInflated(entry);
	if(load == ZIP_OPEN)
		++gZipStats.opened;
	if(member)
	{
		if(load != ZIP_OPEN)
		{
			if(member->ready)
				member = NULL;
			else
				++member->refs;
			pthread_mutex_unlock(&gZipLock);
			return member;
		}
		++gZipStats.cacheHits;
		if(member->load == ZIP_PREDICT && !member->used)
			++gZipStats.predictionHits;
		member->used = 1;
		++member->refs;
		while(!member->ready)
			pthread_cond_wait(&gZipReady, &gZipLock);
		if(!member->data)
		{
			ReleaseInflated(member);
			member = NULL;
		}
		pthread_mutex_unlock(&gZipLock);
		return member;
	}

	int cacheable = current && entry->size < ZIP_CACHE_BYTES;
	if(load == ZIP_PREDICT && (!cacheable || gZipWorkers || entry->size >= ZIP_PREDICT_BYTES ||
		entry->csize >= ZIP_PREDICT_BYTES || HasUnusedPrediction() || !MakeZipRoom((size_t)entry->size + 1)))
	{
		pthread_mutex_unlock(&gZipLock);
		return NULL;
	}
	if(load == ZIP_PREPARE && (!cacheable || gZipDemandWorkers || !MakeZipRoom((size_t)entry->size + 1)))
	{
		pthread_mutex_unlock(&gZipLock);
		return NULL;
	}
	int fd = source >= 0 ? fcntl(source, F_DUPFD_CLOEXEC, 0) : -1;
	member = fd >= 0 ? calloc(1, sizeof *member) : NULL;
	if(!member)
	{
		pthread_mutex_unlock(&gZipLock);
		if(fd >= 0)
			close(fd);
		return NULL;
	}
	*member = (DiscInflated_t){.id = ++gZipNextId, .offset = entry->data, .compressedSize = entry->csize,
		.size = (uint32_t)entry->size, .crc = entry->check, .refs = 1, .fd = fd, .load = load};
	if(load != ZIP_OPEN && !StartInflateWorker(member))
	{
		pthread_mutex_unlock(&gZipLock);
		close(fd);
		free(member);
		return NULL;
	}
	if(load != ZIP_OPEN || (cacheable && MakeZipRoom((size_t)entry->size + 1)))
	{
		++member->refs;
		member->next = gZipEntries;
		gZipEntries = member;
		gZipBytes += (size_t)entry->size + 1;
		++gZipCount;
		if(gZipBytes > gZipStats.peakCacheBytes)
			gZipStats.peakCacheBytes = gZipBytes;
	}
	switch(load)
	{
		case ZIP_OPEN: ++gZipStats.synchronous; break;
		case ZIP_PREPARE: ++gZipStats.prepared; break;
		case ZIP_PREDICT: ++gZipStats.predicted; break;
	}
	pthread_mutex_unlock(&gZipLock);

	if(load == ZIP_OPEN)
	{
		Inflate(member);
		if(!member->data)
		{
			OsPosix_ReleaseDiscRead(member);
			return NULL;
		}
	}
	return member;
}

OsDiscRead_t* Disc_Prepare(const VolEntry_t* entry)
{
	if(!entry || entry->isDir || !entry->readable || entry->method != 8 || entry->size >= ZIP_CACHE_BYTES)
		return NULL;
	DiscInflated_t* pending = OpenInflated(entry, ZIP_PREPARE);
	VolEntry_t next;
	pthread_mutex_lock(&gZipLock);
	int predicted = PredictNext(entry, &next);
	DiscInflated_t* found = predicted && !pending ? FindInflated(entry) : NULL;
	int warm = found && found->ready;
	pthread_mutex_unlock(&gZipLock);
	if(warm)
		OsPosix_ReleaseDiscRead(OpenInflated(&next, ZIP_PREDICT));
	return pending;
}

int OsPosix_DiscReadReady(OsDiscRead_t* pending)
{
	pthread_mutex_lock(&gZipLock);
	int ready = pending->ready;
	pthread_mutex_unlock(&gZipLock);
	return ready;
}

void OsPosix_ReleaseDiscRead(OsDiscRead_t* pending)
{
	if(pending)
	{
		pthread_mutex_lock(&gZipLock);
		ReleaseInflated(pending);
		pthread_mutex_unlock(&gZipLock);
	}
}

void OsPosix_LogDiscReads(void)
{
	pthread_mutex_lock(&gZipLock);
	if(gZipStats.opened || gZipStats.prepared || gZipStats.predicted)
		fprintf(stderr, "bgi: ZIP reads: opened %llu, reused %llu, sync %llu, background %llu, "
			"predicted %llu, prediction hits %llu, inflated bytes %llu, peak cache bytes %llu\n",
			(unsigned long long)gZipStats.opened,(unsigned long long)gZipStats.cacheHits,
			(unsigned long long)gZipStats.synchronous,(unsigned long long)gZipStats.prepared,
			(unsigned long long)gZipStats.predicted,(unsigned long long)gZipStats.predictionHits,
			(unsigned long long)gZipStats.inflatedBytes,(unsigned long long)gZipStats.peakCacheBytes);
	memset(&gZipStats, 0, sizeof gZipStats);
	pthread_mutex_unlock(&gZipLock);
}

int VolIn_ReadAt(const VolIn_t* file, uint64_t offset, void* buf, size_t size)
{
	FILE* stream = (FILE*)file;
	return offset <= INT64_MAX && !fseeko(stream, (off_t)offset, SEEK_SET) && fread(buf, 1, size, stream) == size;
}

int VolList_Add(VolList_t* list, const char* path, const VolEntry_t* entry)
{
	if(list->count == VOL_MAX_ENTRIES)
		return 0;
	if(list->count == list->capacity)
	{
		uint32_t capacity = list->capacity ? list->capacity * 2 : 256;
		VolEntry_t* entries = realloc(list->entries, capacity * sizeof *entries);
		if(!entries)
			return 0;
		list->entries = entries;
		list->capacity = capacity;
	}
	char* copy = strdup(path);
	if(!copy)
		return 0;
	list->entries[list->count] = *entry;
	list->entries[list->count++].path = copy;
	return 1;
}

uint32_t VolList_Count(const VolList_t* list)
{
	return list->count;
}

VolEntry_t* VolList_At(VolList_t* list, uint32_t index)
{
	return index < list->count ? &list->entries[index] : NULL;
}

static void FreeEntries(VolList_t* list)
{
	for(uint32_t i = 0; i < list->count; i++)
		free(list->entries[i].path);
	free(list->entries);
	memset(list, 0, sizeof *list);
}

static int CompareEntries(const void* a, const void* b)
{
	return strcasecmp(((const VolEntry_t*)a)->path, ((const VolEntry_t*)b)->path);
}

/* A name that marks the directory holding the game: the IPL, the shared
 * script archive, or a localized one (system.tc.arc and its kin), which is
 * all a translated distribution may ship. */
static int RootMarker(const char* name)
{
	return !strcasecmp(name, "ipl._bp") || !strcasecmp(name, "system.arc") ||
		OsPosix_IsLocalizedSystemArc(name);
}

static void FindGameRoot(const VolList_t* list, char* root)
{
	size_t bestDepth = VOL_NAME_MAX;
	root[0] = 0;
	for(uint32_t i = 0; i < list->count; i++)
	{
		const VolEntry_t* entry = &list->entries[i];
		const char* name = strrchr(entry->path, '/');
		name = name ? name + 1 : entry->path;
		size_t prefix = (size_t)(name - entry->path);
		if(entry->isDir || !entry->readable || !entry->size || !RootMarker(name))
			continue;
		size_t depth = 0;
		for(size_t j = 0; j < prefix; j++)
			depth += entry->path[j] == '/';
		if(depth < bestDepth)
		{
			memcpy(root, entry->path, prefix);
			root[prefix] = 0;
			bestDepth = depth;
		}
		if(!depth)
			break;
	}
}

/* Mount a container read in place: an ISO 9660/UDF image or a ZIP archive.
 * The two formats are told apart by their first bytes (and an archive with
 * a header in front of its first record still answers the ISO probe with a
 * failure before the ZIP one is tried). */
int OsPosix_MountDisc(const char* path)
{
	FILE* file = NULL;
	VolList_t list = {0};
	char stored[PATH_MAX] = "";
	if(path && *path)
	{
		struct stat st;
		uint8_t magic[4];
		int zip = 0, ok;
		file = fopen(path, "rb");
		if(!file || fstat(fileno(file), &st) || !S_ISREG(st.st_mode) || st.st_size <= 0)
		{
			if(file)
				fclose(file);
			return 0;
		}
		if(VolIn_ReadAt(file, 0, magic, sizeof magic) && !memcmp(magic, "PK\3\4", 4))
			zip = 1;
		if(zip)
			ok = Zip_Read(file, (uint64_t)st.st_size, &list) > 0 && list.count;
		else
		{
			ok = Iso_Read(file, (uint64_t)st.st_size, &list) && list.count;
			if(!ok && !list.count)
				ok = Zip_Read(file, (uint64_t)st.st_size, &list) > 0 && list.count;
		}
		if(!ok || strlen(path) >= sizeof stored)
		{
			fclose(file);
			FreeEntries(&list);
			return 0;
		}
		strcpy(stored, path);
		qsort(list.entries, list.count, sizeof *list.entries, CompareEntries);
	}
	pthread_mutex_lock(&gZipLock);
	ClearZipCache();
	gZipVersionKnown = 0;
	if(!file)
		while(gZipWorkers)
			pthread_cond_wait(&gZipReady, &gZipLock);
	if(gDiscFile)
		fclose(gDiscFile);
	FreeEntries(&gDisc);
	gDisc = list;
	gDiscFile = file;
	strcpy(gDiscPath, stored);
	FindGameRoot(&gDisc, gDiscRoot);
	pthread_mutex_unlock(&gZipLock);
	return 1;
}

/* Read-only views of the mounted index for the launcher's image probe: the
 * entries carry the image-relative path, the byte range and the same flags
 * the file services use. Disc_At walks the sorted list (the paths compare
 * case-insensitively, see CompareEntries). */
uint32_t Disc_Count(void)
{
	return gDiscFile ? gDisc.count : 0;
}

const VolEntry_t* Disc_At(uint32_t index)
{
	return gDiscFile && index < gDisc.count ? &gDisc.entries[index] : NULL;
}

const char* Disc_Root(void)
{
	return gDiscFile ? gDiscRoot : "";
}

const char* Disc_ImagePath(void)
{
	return gDiscFile ? gDiscPath : "";
}

int Disc_Dup(void)
{
	return gDiscFile ? fcntl(fileno(gDiscFile), F_DUPFD_CLOEXEC, 0) : -1;
}

int OsPosix_DiscMounted(void)
{
	return gDiscFile != NULL;
}

/* A read handle on one entry. A stored entry keeps a duplicated descriptor,
 * so it stays readable after the container is unmounted (as the file
 * services always allowed); a deflated ZIP entry uses immutable cached data. */
int Disc_Open(const VolEntry_t* entry, DiscHandle_t* handle)
{
	memset(handle, 0, sizeof *handle);
	handle->fd = -1;
	if(!entry || entry->isDir || !entry->readable || entry->size > UINT32_MAX)
		return 0;
	if(entry->method == 8)
	{
		handle->inflated = OpenInflated(entry, ZIP_OPEN);
		if(!handle->inflated)
			return 0;
		handle->size = handle->inflated->size;
		return 1;
	}
	if(!entry->stored || !gDiscFile)
		return 0;
	handle->fd = Disc_Dup();
	if(handle->fd < 0)
		return 0;
	handle->offset = entry->data;
	handle->size = (uint32_t)entry->size;
	return 1;
}

uint32_t Disc_Read(DiscHandle_t* handle, void* buf, uint32_t n)
{
	uint32_t done = 0;
	if(!handle || (handle->fd < 0 && !handle->inflated))
		return 0;
	if(handle->position >= handle->size)
		return 0;
	n = BGI_MIN(n, handle->size - (uint32_t)handle->position);
	if(handle->inflated)
	{
		memcpy(buf, handle->inflated->data + handle->position, n);
		handle->position += n;
		return n;
	}
	while(done < n)
	{
		ssize_t bytes = pread(handle->fd, (uint8_t*)buf + done, n - done, (off_t)(handle->offset + handle->position));
		if(bytes < 0 && errno == EINTR)
			continue;
		if(bytes <= 0)
			break;
		done += (uint32_t)bytes;
		handle->position += (uint64_t)bytes;
	}
	return done;
}

void Disc_Close(DiscHandle_t* handle)
{
	if(!handle)
		return;
	if(handle->fd >= 0)
		close(handle->fd);
	OsPosix_ReleaseDiscRead(handle->inflated);
	memset(handle, 0, sizeof *handle);
	handle->fd = -1;
}

uint64_t Disc_InflatedId(const DiscHandle_t* handle)
{
	return handle->inflated ? handle->inflated->id : 0;
}

static uint32_t LowerBound(const char* name)
{
	uint32_t begin = 0, end = gDisc.count;
	while(begin < end)
	{
		uint32_t mid = begin + (end - begin) / 2;
		if(strcasecmp(gDisc.entries[mid].path, name) < 0)
			begin = mid + 1;
		else
			end = mid;
	}
	return begin;
}

const VolEntry_t* Disc_Find(const char* relative)
{
	static const VolEntry_t root = {.isDir = 1};
	char path[VOL_NAME_MAX];
	if(!gDiscFile || !relative)
		return NULL;
	if(!relative[0] || !strcmp(relative, "."))
		return &root;
	if(snprintf(path, sizeof path, "%s%s", gDiscRoot, relative) >= (int)sizeof path)
		return NULL;
	uint32_t at = LowerBound(path);
	return at < gDisc.count && !strcasecmp(gDisc.entries[at].path, path) ? &gDisc.entries[at] : NULL;
}

const VolEntry_t* Disc_Next(const char* directory, uint32_t* index, const char** name)
{
	char prefix[VOL_NAME_MAX];
	if(!gDiscFile || !directory)
		return NULL;
	int len = snprintf(prefix, sizeof prefix, "%s%s%s", gDiscRoot, directory, directory[0] ? "/" : "");
	if(len < 0 || len >= (int)sizeof prefix)
		return NULL;
	if(!*index)
		*index = LowerBound(prefix);
	while(*index < gDisc.count)
	{
		const VolEntry_t* entry = &gDisc.entries[(*index)++];
		if(strncasecmp(entry->path, prefix, (size_t)len))
		{
			*index = gDisc.count;
			break;
		}
		const char* leaf = entry->path + len;
		if(*leaf && !strchr(leaf, '/'))
		{
			*name = leaf;
			return entry;
		}
	}
	return NULL;
}

size_t Vol_PutUtf8(char* out, size_t off, size_t cap, uint32_t cp)
{
	if(cp < 0x80)
	{
		if(off + 1 < cap)
			out[off++] = (char)cp;
	}
	else if(cp < 0x800)
	{
		if(off + 2 < cap)
		{
			out[off++] = (char)(0xc0 | (cp >> 6));
			out[off++] = (char)(0x80 | (cp & 0x3f));
		}
	}
	else if(cp < 0x10000)
	{
		if(off + 3 < cap)
		{
			out[off++] = (char)(0xe0 | (cp >> 12));
			out[off++] = (char)(0x80 | ((cp >> 6) & 0x3f));
			out[off++] = (char)(0x80 | (cp & 0x3f));
		}
	}
	else if(off + 4 < cap)
	{
		out[off++] = (char)(0xf0 | (cp >> 18));
		out[off++] = (char)(0x80 | ((cp >> 12) & 0x3f));
		out[off++] = (char)(0x80 | ((cp >> 6) & 0x3f));
		out[off++] = (char)(0x80 | (cp & 0x3f));
	}
	return off;
}

int Vol_PutUtf16Be(const uint8_t* raw, size_t n, char* out, size_t cap)
{
	size_t off = 0, i;
	for(i = 0; i + 1 < n; i += 2)
	{
		uint32_t c = ((uint32_t)raw[i] << 8) | raw[i + 1];
		if(c >= 0xd800 && c < 0xdc00 && i + 3 < n)
		{
			uint32_t d = ((uint32_t)raw[i + 2] << 8) | raw[i + 3];
			if(d >= 0xdc00 && d < 0xe000)
			{
				c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
				i += 2;
			}
		}
		if(c < 0x20 || c == '/' || c == '\\')
			return 0;
		off = Vol_PutUtf8(out, off, cap, c);
	}
	out[off] = 0;
	return 1;
}

void Vol_SetTime(VolEntry_t* e, int year, int month, int day, int hour, int min, int sec, int zoneMin)
{
	int64_t days, secs;
	int y, m;
	if(month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 59)
		return;

	if(year < 1601 || year > 9999)
		return;
	// the days since 1 January 1601 (the civil calendar counted from March)
	y = month <= 2 ? year - 1 : year;
	m = month <= 2 ? month + 9 : month - 3;
	days = (int64_t)365 * y + y / 4 - y / 100 + y / 400 + (153 * m + 2) / 5 + day - 1;
	days -= (int64_t)365 * 1600 + 1600 / 4 - 1600 / 100 + 1600 / 400 + (153 * 10 + 2) / 5; // 1 January 1601 is March-year 1600, month 10, day 1
	secs = days * 86400 + hour * 3600 + min * 60 + sec - (int64_t)zoneMin * 60;
	if(secs > 0)
		e->mtime = (uint64_t)secs * 10000000u;
}

