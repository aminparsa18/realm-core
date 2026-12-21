/*************************************************************************
 *
 * Copyright 2016 Realm Inc.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 **************************************************************************/

#ifndef REALM_SORT_DESCRIPTOR_HPP
#define REALM_SORT_DESCRIPTOR_HPP

#include <vector>
#include <unordered_set>
#include <realm/cluster.hpp>
#include <realm/path.hpp>
#include <realm/mixed.hpp>
#include <realm/util/bind_ptr.hpp>


namespace realm {

class SortDescriptor;
class ConstTableRef;
class Group;
class KeyValues;

enum class DescriptorType { Sort, Distinct, Limit, Filter, Reverse, Skip };

struct LinkPathPart {
    // Constructor for forward links
    LinkPathPart(ColKey col_key)
        : column_key(col_key)
    {
    }
    // Constructor for backward links. Source table must be a valid table.
    LinkPathPart(ColKey col_key, ConstTableRef source);
    // Each step in the path can be a forward or a backward link.
    // In case of a backlink, the column_key indicates the origin link column
    // (the forward link column in the origin table), not the backlink column
    // itself.
    ColKey column_key;
    // "from" is omitted to indicate forward links, if it is valid then
    // this path describes a backlink originating from the column from[column_key]
    TableKey from;
};

class BaseDescriptor {
public:
    struct IndexPair {
        IndexPair(ObjKey k, size_t i)
            : key_for_object(k)
            , index_in_view(i)
        {
        }
        bool operator<(const IndexPair& other) const
        {
            return index_in_view < other.index_in_view;
        }
        ObjKey key_for_object;
        size_t index_in_view;
        Mixed cached_value;
    };
    class IndexPairs : public std::vector<BaseDescriptor::IndexPair> {
    public:
        size_t m_removed_by_limit = 0;
    };
    class Sorter {
    public:
        Sorter(std::vector<std::vector<ExtendedColumnKey>> const& columns, std::vector<bool> const& ascending,
               Table const& root_table, const IndexPairs& indexes);
        Sorter() {}

        bool operator()(IndexPair i, IndexPair j, bool total_ordering = true) const;

        bool has_links() const
        {
            return std::any_of(m_columns.begin(), m_columns.end(), [](auto&& col) {
                return !col.translated_keys.empty();
            });
        }

        bool any_is_null(IndexPair i) const
        {
            return std::any_of(m_columns.begin(), m_columns.end(), [=](auto&& col) {
                return !col.translated_keys.empty() && !col.translated_keys[i.index_in_view];
            });
        }
        void cache_first_column(IndexPairs& v);

        // Compare a row whose link chain is null as if the value at its end were null (used by DISTINCT when it
        // keeps such rows), instead of ordering null chains after every value.
        void set_null_links_are_null(bool value)
        {
            m_null_links_are_null = value;
        }

    private:
        Mixed column_value(size_t t, ObjKey key) const;

        struct SortColumn {
            SortColumn(const Table* t, ExtendedColumnKey c, bool a)
                : table(t)
                , col_key(c)
                , ascending(a)
            {
            }
            std::vector<ObjKey> translated_keys;

            const Table* table;
            ExtendedColumnKey col_key;
            bool ascending;
        };
        std::vector<SortColumn> m_columns;
        struct ObjCache {
            ObjKey key;
            Mixed value;
        };
        using TableCache = std::vector<ObjCache>;
        mutable std::vector<TableCache> m_cache;
        bool m_null_links_are_null = false;

        friend class ObjList;
    };

    BaseDescriptor() = default;
    virtual ~BaseDescriptor() = default;
    virtual bool is_valid() const noexcept = 0;
    virtual bool need_indexpair() const noexcept
    {
        return false;
    }
    virtual std::string get_description(ConstTableRef attached_table) const = 0;
    virtual std::unique_ptr<BaseDescriptor> clone() const = 0;
    virtual DescriptorType get_type() const = 0;
    virtual void collect_dependencies(const Table*, std::vector<TableKey>&) const {}
    virtual Sorter sorter(Table const&, const IndexPairs&) const
    {
        return {};
    }
    // Do what you have to do
    virtual void execute(IndexPairs&, const Sorter&, const BaseDescriptor*) const {}
    virtual void execute(const Table&, KeyValues&, const BaseDescriptor*) const {}
};


// ColumnsDescriptor encapsulates a reference to a set of columns (possibly over
// links), which is used to indicate the criteria columns for sort and distinct.
class ColumnsDescriptor : public BaseDescriptor {
public:
    ColumnsDescriptor() = default;

    // Create a descriptor for the given columns on the given table.
    // Each vector in `column_keys` represents a chain of columns, where
    // all but the last are Link columns (n.b.: LinkList and Backlink are not
    // supported), and the final is any column type that can be sorted on.
    // `column_keys` must be non-empty, and each vector within it must also
    // be non-empty.
    ColumnsDescriptor(std::vector<std::vector<ExtendedColumnKey>> column_keys);

    // returns whether this descriptor is valid and can be used for sort or distinct
    bool is_valid() const noexcept override
    {
        return !m_column_keys.empty();
    }
    void collect_dependencies(const Table* table, std::vector<TableKey>& table_keys) const override;

protected:
    std::vector<std::vector<ExtendedColumnKey>> m_column_keys;
};

class DistinctDescriptor : public ColumnsDescriptor {
public:
    DistinctDescriptor() = default;
    DistinctDescriptor(std::vector<std::vector<ExtendedColumnKey>> column_keys)
        : ColumnsDescriptor(std::move(column_keys))
    {
    }

    std::unique_ptr<BaseDescriptor> clone() const override;

    bool need_indexpair() const noexcept override
    {
        return true;
    }

    DescriptorType get_type() const override
    {
        return DescriptorType::Distinct;
    }

    Sorter sorter(Table const& table, const IndexPairs& indexes) const override;
    void execute(IndexPairs& v, const Sorter& predicate, const BaseDescriptor* next) const override;

    std::string get_description(ConstTableRef attached_table) const override;

    // By default a row with a null link on the way to a distinct column is removed. When null links are kept (LINQ
    // DistinctBy and GroupBy in the .NET binding), such a row counts as having a null value there, so the rows with
    // a null link and those with a null value share one key.
    void set_keep_null_links(bool value)
    {
        m_keep_null_links = value;
    }
    bool keeps_null_links() const
    {
        return m_keep_null_links;
    }

private:
    bool m_keep_null_links = false;
};


class SortDescriptor : public ColumnsDescriptor {
public:
    // Create a sort descriptor for the given columns on the given table.
    // See ColumnsDescriptor for restrictions on `column_keys`.
    // The sort order can be specified by using `ascending` which must either be
    // empty or have one entry for each column index chain.
    SortDescriptor(std::vector<std::vector<ExtendedColumnKey>> column_indices, std::vector<bool> ascending = {});
    SortDescriptor() = default;
    ~SortDescriptor() = default;
    std::unique_ptr<BaseDescriptor> clone() const override;

    bool need_indexpair() const noexcept override
    {
        return true;
    }

    DescriptorType get_type() const override
    {
        return DescriptorType::Sort;
    }

    util::Optional<bool> is_ascending(size_t ndx) const
    {
        if (ndx < m_ascending.size()) {
            return util::Optional<bool>(m_ascending[ndx]);
        }
        return util::none;
    }

    enum class MergeMode {
        /// If another sort has just been applied, merge before it, so it takes primary precedence
        /// this is used for time based scenarios where building the last applied sort is the most important
        /// default historical behaviour
        append,
        /// If another sort has just been applied, merge after it to take secondary precedence
        /// this is used to construct sorts in a builder pattern where the first applied sort remains the most
        /// important
        prepend,
        /// Replace this sort descriptor with another
        replace
    };

    void merge(SortDescriptor&& other, MergeMode mode);

    Sorter sorter(Table const& table, const IndexPairs& indexes) const override;

    void execute(IndexPairs& v, const Sorter& predicate, const BaseDescriptor* next) const override;

    std::string get_description(ConstTableRef attached_table) const override;

private:
    std::vector<bool> m_ascending;
};

class LimitDescriptor : public BaseDescriptor {
public:
    LimitDescriptor(size_t limit)
        : m_limit(limit)
    {
    }
    LimitDescriptor() = default;
    ~LimitDescriptor() = default;

    bool is_valid() const noexcept override
    {
        return m_limit != size_t(-1);
    }
    std::string get_description(ConstTableRef attached_table) const override;
    std::unique_ptr<BaseDescriptor> clone() const override;
    size_t get_limit() const noexcept
    {
        return m_limit;
    }

    DescriptorType get_type() const override
    {
        return DescriptorType::Limit;
    }

    void execute(const Table&, KeyValues&, const BaseDescriptor*) const override;

private:
    size_t m_limit = size_t(-1);
};

// Reverses the rows produced by the steps before it (LINQ Reverse in the .NET binding). Whatever order those steps
// produce, including the table or collection order when nothing sorts, comes out backwards.
class ReverseDescriptor : public BaseDescriptor {
public:
    bool is_valid() const noexcept override
    {
        return true;
    }
    std::string get_description(ConstTableRef attached_table) const override;
    std::unique_ptr<BaseDescriptor> clone() const override;

    DescriptorType get_type() const override
    {
        return DescriptorType::Reverse;
    }

    void execute(const Table&, KeyValues&, const BaseDescriptor*) const override;
};

// Drops the first rows produced by the steps before it (LINQ Skip in the .NET binding).
class SkipDescriptor : public BaseDescriptor {
public:
    SkipDescriptor(size_t count)
        : m_count(count)
    {
    }
    bool is_valid() const noexcept override
    {
        return true;
    }
    std::string get_description(ConstTableRef attached_table) const override;
    std::unique_ptr<BaseDescriptor> clone() const override;
    size_t get_count() const noexcept
    {
        return m_count;
    }

    DescriptorType get_type() const override
    {
        return DescriptorType::Skip;
    }

    void execute(const Table&, KeyValues&, const BaseDescriptor*) const override;

private:
    size_t m_count;
};

// A filter predicate that is built for the table the descriptor runs on. A descriptor ordering is copied to the
// notifier thread and runs there against another transaction, so a predicate that depends on the transaction (such as
// a Query) cannot be captured once: bind() is called once per execution, with that execution's table.
class TableBoundPredicate {
public:
    virtual ~TableBoundPredicate() = default;
    virtual std::function<bool(const Obj&)> bind(const Table& table) const = 0;
    // Tables other than `table` whose changes can change the result, so that views are run again when they change.
    virtual void collect_dependencies(const Table&, std::vector<TableKey>&) const {}
    virtual std::string get_description() const = 0;
};

class FilterDescriptor : public BaseDescriptor {
public:
    FilterDescriptor(std::function<bool(const Obj&)> fn)
        : m_predicate(std::move(fn))
    {
    }
    FilterDescriptor(std::shared_ptr<const TableBoundPredicate> predicate)
        : m_bound_predicate(std::move(predicate))
    {
    }
    FilterDescriptor() = default;
    ~FilterDescriptor() = default;

    bool is_valid() const noexcept override
    {
        return m_predicate != nullptr || m_bound_predicate != nullptr;
    }
    std::string get_description(ConstTableRef attached_table) const override;
    std::unique_ptr<BaseDescriptor> clone() const override;

    DescriptorType get_type() const override
    {
        return DescriptorType::Filter;
    }

    void collect_dependencies(const Table* table, std::vector<TableKey>& table_keys) const override;
    void execute(const Table&, KeyValues&, const BaseDescriptor*) const override;

private:
    std::function<bool(const Obj&)> m_predicate;
    std::shared_ptr<const TableBoundPredicate> m_bound_predicate;
};

class DescriptorOrdering : public util::AtomicRefCountBase {
public:
    DescriptorOrdering() = default;
    DescriptorOrdering(const DescriptorOrdering&);
    DescriptorOrdering(DescriptorOrdering&&) = default;
    DescriptorOrdering& operator=(const DescriptorOrdering&);
    DescriptorOrdering& operator=(DescriptorOrdering&&) = default;

    void append_sort(SortDescriptor sort, SortDescriptor::MergeMode mode = SortDescriptor::MergeMode::prepend);
    void append_distinct(DistinctDescriptor distinct);
    void append_limit(LimitDescriptor limit);
    void append_filter(FilterDescriptor predicate);
    void append_reverse();
    void append_skip(size_t count);
    void append(const DescriptorOrdering& other);
    void append(DescriptorOrdering&& other);
    realm::util::Optional<size_t> get_min_limit() const;
    /// Remove all LIMIT statements from this descriptor ordering, returning the
    /// minimum LIMIT value that existed. If there was no LIMIT statement,
    /// returns `none`.
    util::Optional<size_t> remove_all_limits();
    bool will_limit_to_zero() const;
    DescriptorType get_type(size_t index) const;
    bool is_empty() const
    {
        return m_descriptors.empty();
    }
    size_t size() const
    {
        return m_descriptors.size();
    }
    const BaseDescriptor* operator[](size_t ndx) const;
    // Whether a step reorders the rows (a sort or a reverse): the results are then not in table order.
    bool will_apply_sort() const;
    bool will_apply_distinct() const;
    bool will_apply_limit() const;
    bool will_apply_filter() const;
    bool will_apply_skip() const;
    // The rows that the leading LIMIT and SKIP steps keep, as a range [begin, end) of the rows before them. Every
    // row count after those steps follows from it: a count of n rows becomes min(n, end) - begin, or 0. Returns
    // whether every step is a LIMIT, SKIP, SORT or REVERSE, so that the range gives the row count of the whole
    // ordering (sorts and reverses never change a count).
    bool get_row_window(size_t& begin, size_t& end) const;
    // The same range over the leading LIMIT and SKIP steps only, which can cap how many rows a query collects.
    void get_leading_row_window(size_t& begin, size_t& end) const;
    std::string get_description(ConstTableRef target_table) const;
    void collect_dependencies(const Table* table);
    void get_versions(const Group* group, TableVersions& versions) const;

private:
    std::vector<std::unique_ptr<BaseDescriptor>> m_descriptors;
    std::vector<TableKey> m_dependencies;
};
} // namespace realm

#endif /* REALM_SORT_DESCRIPTOR_HPP */
