#include "game/data/gcf_internal.h"

#include <new>
#include <stdint.h>
#include <string.h>

namespace {

// GCF offsets are signed and relative to the record, including list entries.
// Widen only the records and pointer lists; strings stay in the original file.
class Decoder {
public:
    Decoder(const void *raw, size_t size, void *storage = nullptr)
        : raw_(static_cast<const uint8_t *>(raw)), size_(size), storage_(static_cast<uint8_t *>(storage)) {}

    GcfHeader *header()
    {
        auto *header = allocate<GcfHeader>(1);
        const int32_t count = i32(0);
        const size_t table = relative(0, 4);
        if (!ok_ || count <= 0 || count > 64 || !fits(table, size_t(count) * 8)) {
            ok_ = false;
            return nullptr;
        }
        auto *sections = allocate<GcfSectionRef>(count);
        for (int i = 0; i < count && ok_; ++i) {
            const size_t entry = table + size_t(i) * 8;
            const int type = i32(entry);
            void *data = section(type, entry + 4);
            if (sections)
                sections[i] = {type, data};
        }
        if (header)
            *header = {count, sections};
        return header;
    }

    bool valid() const { return ok_; }
    size_t bytes() const { return used_; }

private:
    template <class T>
    T *allocate(size_t count)
    {
        // Bound expansion from malicious offset reuse (valid layouts are
        // dominated by fixed-size records and widen by less than this).
        const size_t max = size_ * 4;
        const size_t at = (used_ + alignof(T) - 1) & ~(alignof(T) - 1);
        if (at > max || count > (max - at) / sizeof(T)) {
            ok_ = false;
            return nullptr;
        }
        used_ = at + count * sizeof(T);
        return storage_ && count ? ::new (static_cast<void *>(storage_ + at)) T[count] : nullptr;
    }

    template <class T>
    T *record(const T &value)
    {
        T *out = allocate<T>(1);
        if (out)
            *out = value;
        return out;
    }

    bool fits(size_t off, size_t n) const { return off <= size_ && n <= size_ - off; }

    int32_t i32(size_t off)
    {
        if (!fits(off, 4)) {
            ok_ = false;
            return 0;
        }
        const uint8_t *p = raw_ + off;
        return static_cast<int32_t>(uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
    }

    int16_t i16(size_t off)
    {
        if (!fits(off, 2)) {
            ok_ = false;
            return 0;
        }
        return static_cast<int16_t>(raw_[off] | raw_[off + 1] << 8);
    }

    int8_t i8(size_t off)
    {
        if (!fits(off, 1)) {
            ok_ = false;
            return 0;
        }
        return static_cast<int8_t>(raw_[off]);
    }

    size_t relative(size_t base, size_t field)
    {
        const int64_t offset = static_cast<int64_t>(base) + i32(field);
        if (offset < 0 || static_cast<uint64_t>(offset) >= size_) {
            ok_ = false;
            return 0;
        }
        return static_cast<size_t>(offset);
    }

    const char *str(size_t base, size_t field)
    {
        const size_t off = relative(base, field);
        if (!ok_ || !memchr(raw_ + off, 0, size_ - off)) {
            ok_ = false;
            return nullptr;
        }
        return reinterpret_cast<const char *>(raw_ + off);
    }

    template <class T>
    T **list(size_t base, size_t countField, int &count, T *(Decoder::*decode)(size_t))
    {
        count = i32(countField);
        if (!ok_ || count == 0)
            return nullptr;
        const size_t table = relative(base, countField + 4);
        if (count < 0 || size_t(count) > (size_ - table) / 4) {
            ok_ = false;
            return nullptr;
        }
        auto **entries = allocate<T *>(static_cast<size_t>(count));
        for (int i = 0; i < count && ok_; ++i) {
            const size_t off = relative(base, table + size_t(i) * 4);
            if (!ok_)
                break;
            T *entry = (this->*decode)(off);
            if (entries)
                entries[i] = entry;
        }
        return entries;
    }

    template <class T, class Entry>
    T *section_list(size_t off, Entry *(Decoder::*decode)(size_t))
    {
        int count;
        auto **entries = list(off, off, count, decode);
        return record(T{count, entries});
    }

    template <class T, class Entry>
    T *named_list(size_t off, Entry *(Decoder::*decode)(size_t))
    {
        const char *name = str(off, off);
        int count;
        auto **entries = list(off, off + 4, count, decode);
        return record(T{name, count, entries});
    }

    GcfCar *car(size_t off)
    {
        return record(GcfCar{str(off, off), str(off, off + 4), i16(off + 8), i16(off + 10), i32(off + 12)});
    }
    GcfCarCategory *cars(size_t off) { return named_list<GcfCarCategory>(off, &Decoder::car); }
    GcfCourse *course(size_t off)
    {
        return record(GcfCourse{str(off, off), i8(off + 4), i8(off + 5), i16(off + 6), i32(off + 8)});
    }
    GcfCourseList *courses(size_t off) { return named_list<GcfCourseList>(off, &Decoder::course); }
    GcfPrizeCar *prize(size_t off)
    {
        return record(GcfPrizeCar{i32(off), str(off, off + 4), i32(off + 8), i32(off + 12)});
    }
    GcfPrizeSet *prizes(size_t off) { return named_list<GcfPrizeSet>(off, &Decoder::prize); }
    GcfNamed *named(size_t off) { return record(GcfNamed{str(off, off), i32(off + 4)}); }
    GcfDemo *demo(size_t off)
    {
        return record(GcfDemo{str(off, off), str(off, off + 4), str(off, off + 8), i32(off + 12), i32(off + 16)});
    }

    void *section(int type, size_t field)
    {
        switch (type) {
        case GCF_GENERAL: {
            const size_t off = relative(0, field);
            return record(GcfGeneral{i32(off), i32(off + 4)});
        }
        case GCF_EVENTS:
        case GCF_TABLE_06:
        case GCF_SERVICES:
        case GCF_CARD_DEMOS: return section_list<GcfNamedTable>(relative(0, field), &Decoder::named);
        case GCF_CARS:       return section_list<GcfCarSection>(relative(0, field), &Decoder::cars);
        case GCF_COURSES:    return section_list<GcfCourseSection>(relative(0, field), &Decoder::courses);
        case GCF_DEMOS:      return section_list<GcfDemoSection>(relative(0, field), &Decoder::demo);
        case GCF_PRIZES:     return section_list<GcfPrizeSection>(relative(0, field), &Decoder::prizes);
        default:             return nullptr; // Unknown sections are not read by the game.
        }
    }

    const uint8_t *raw_;
    size_t size_;
    uint8_t *storage_;
    size_t used_ = 0;
    bool ok_ = true;
};

} // namespace

GcfHeader *gcf_decode(const void *file, size_t size, void *(*alloc)(size_t))
{
    if (!file || size < 8 || size > SIZE_MAX / 8)
        return nullptr;
    Decoder measure(file, size);
    measure.header();
    if (!measure.valid())
        return nullptr;
    void *storage = alloc(measure.bytes());
    return storage ? Decoder(file, size, storage).header() : nullptr;
}
