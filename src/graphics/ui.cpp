#include "raven/graphics/ui.hpp"
#include "raven/graphics/damage_regions.hpp"
#include "raven/graphics/utf8.hpp"
#include "raven/graphics/grapheme.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>
#include <utility>

namespace raven::graphics::ui {
namespace {
void validate(Spec s){
    if(s.direction!=Direction::Leaf&&s.direction!=Direction::Row&&s.direction!=Direction::Column&&s.direction!=Direction::Grid)
        throw std::runtime_error("Invalid UI direction.");
    if(s.direction==Direction::Grid?(s.columns<1||s.columns>max_grid_columns):s.columns!=0)
        throw std::runtime_error("UI grid columns require 1..128, and 0 for other directions.");
    if(s.align_x>3||s.align_y>3)throw std::runtime_error("Invalid UI alignment.");
    for(int value:{s.min_width,s.min_height,s.weight,s.padding,s.gap})
        if(value<0||value>max_dimension)throw std::runtime_error("UI dimensions and weights require 0..4096.");
}
// The last allocatable node cannot be a parent (the tree is full).
// Reserve that index as the root's parent sentinel, leaving three bits
// for visibility and reveal flags without growing the 64-byte record.
constexpr std::uint16_t blocked_bit=0x8000,effective_hidden_bit=0x4000,
    own_hidden_bit=0x2000,parent_mask=0x1fff,no_parent=parent_mask;
static_assert(max_nodes-1<=no_parent);
struct Node {
    Spec spec;
    // Intrusive sibling links keep the tree in one contiguous vector; no
    // per-node child allocations and no recursive traversal.
    NodeId first=no_node,last=no_node,next=no_node;
    // Both counts fit in 16 bits with the enforced 8192-node limit.
    // Parent navigation consumes the existing count slot, not another word.
    std::uint16_t children=0,parent_flags=no_parent;
    int measured_width=0,measured_height=0;
    Rect bounds{};
    std::uint16_t parent_index() const {return parent_flags&parent_mask;}
    bool reveal_blocked() const {return (parent_flags&blocked_bit)!=0;}
    bool own_hidden() const {return (parent_flags&own_hidden_bit)!=0;}
    bool effective_hidden() const {return (parent_flags&effective_hidden_bit)!=0;}
    void set_flag(std::uint16_t mask,bool enabled){
        if(enabled)parent_flags|=mask;
        else parent_flags=static_cast<std::uint16_t>(parent_flags&~mask);
    }
    void set_reveal_blocked(bool blocked){set_flag(blocked_bit,blocked);}
    void set_own_hidden(bool hidden){set_flag(own_hidden_bit,hidden);}
    void set_effective_hidden(bool hidden){set_flag(effective_hidden_bit,hidden);}
};
static_assert(sizeof(Node)==64,"Retained UI nodes must remain 64 bytes.");
bool ascii_only(std::string_view text){
    return std::all_of(text.begin(),text.end(),[](unsigned char c){return c<128;});
}
constexpr std::uint16_t no_anchor=257;
struct Widget {
    NodeId id;
    WidgetSpec spec;
    std::uint16_t cursor=0; // text byte offset or normalized numeric value for range controls
    bool ascii=true; // text fields reject controls, so ASCII has one byte per cluster
    bool trailing=false; // affinity at a mixed-direction visual boundary
    std::uint16_t anchor=no_anchor;
    bool anchor_trailing=false;
    Selection range() const {
        if(anchor==no_anchor)return {cursor,cursor};
        return {std::min(anchor,cursor),std::max(anchor,cursor)};
    }
};
constexpr std::uint32_t hit_index_threshold=16;
struct Placeholder {NodeId id;std::string text;};
// A selected radio group is identified by its retained parent node.
// No per-widget group allocation or scan on routine pointer movement.
constexpr bool exclusive_kind(WidgetKind k){return k==WidgetKind::Radio||k==WidgetKind::Tab;}
constexpr bool toggle_kind(WidgetKind k){return k==WidgetKind::CheckBox||k==WidgetKind::Disclosure||k==WidgetKind::Switch;}
constexpr bool keyboard_number_kind(WidgetKind k){return k==WidgetKind::Slider||k==WidgetKind::SpinBox;}
constexpr bool number_kind(WidgetKind k){return keyboard_number_kind(k)||k==WidgetKind::Progress;}
constexpr int number_step(WidgetKind k){return k==WidgetKind::SpinBox?1:10;}

struct RadioSelection {NodeId parent,selected;};
struct ImageState {
    NodeId id;Handle source;UiImageFit fit;std::uint8_t opacity;
    std::uint64_t revision=0;
    UiImageRegion region{};
};
constexpr std::uint16_t grid_count_mask=0x1fff,grid_aligned=0x2000,grid_uniform_x=0x4000,grid_uniform_y=0x8000;
struct AlignedGridIndex {NodeId parent;std::uint16_t offset;};
struct HitGroup {NodeId parent;std::uint16_t offset,count=0;};
static_assert(sizeof(HitGroup)==8);
static_assert(max_nodes<=std::numeric_limits<std::uint16_t>::max());
struct ScrollState {NodeId id;int offset=0,maximum=0;bool scrollbar=false;};
struct VirtualRows {NodeId id;int count,row_height,first=0;};
bool contains(Rect b,int x,int y){
    return x>=b.x&&y>=b.y&&x<b.x+b.width&&y<b.y+b.height;
}
Rect intersection(Rect a,Rect b){
    const int x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    const int end_x=std::min(a.x+a.width,b.x+b.width),end_y=std::min(a.y+a.height,b.y+b.height);
    if(end_x<=x||end_y<=y)return {};
    return {x,y,end_x-x,end_y-y};
}
Rect unite(Rect a,Rect b){
    if(!a.width||!a.height)return b;
    if(!b.width||!b.height)return a;
    const int x=std::min(a.x,b.x),y=std::min(a.y,b.y);
    return {x,y,std::max(a.x+a.width,b.x+b.width)-x,
        std::max(a.y+a.height,b.y+b.height)-y};
}
struct GridTrack {int start,size;};
inline bool aligned(const Spec& s){return s.align_x||s.align_y;}
inline GridTrack align_track(GridTrack track,int intrinsic,std::uint16_t mode){
    if(!mode)return track;
    const int size=std::min(track.size,intrinsic),spare=track.size-size;
    const int offset=mode==2?spare/2:mode==3?spare:0;
    return {track.start+offset,size};
}
inline void arrange_grid_tracks(GridTrack* tracks,int count,int origin,int extent,int requested_gap){
    if(!count)return;
    const int gap=count>1?std::min(requested_gap,extent/(count-1)):0;
    const int avail=extent-gap*(count-1);
    std::int64_t wanted=0;
    for(int i=0;i<count;++i)wanted+=tracks[i].size;
    const bool shrink=wanted>avail;
    const int extra=shrink?0:avail-static_cast<int>(wanted);
    std::int64_t prefix=0,distributed=0;
    int cursor=origin;
    for(int i=0;i<count;++i){
        auto& track=tracks[i];
        prefix+=track.size;
        int size;
        if(shrink){
            const auto next=prefix*avail/wanted;size=static_cast<int>(next-distributed);distributed=next;
        }else{
            const int next=static_cast<int>(static_cast<std::int64_t>(i+1)*extra/count);
            size=track.size+next-static_cast<int>(distributed);distributed=next;
        }
        track={cursor,size};cursor+=size+gap;
    }
}
struct Tree {
    std::vector<Node> nodes;
    // No per-node clip or per-paint scissor allocation for ordinary trees.
    std::vector<ScrollState> scroll_states;
    std::vector<VirtualRows> virtual_states; // sparse: only opted-in columns
    std::size_t bar_count=0,hidden_count=0;
    std::vector<Rect> visible;
    std::vector<UiDamage> paint_clips;
    // Only wide sibling lists need random access. Narrow and leaf nodes
    // retain their existing intrusive links and fixed-size Node record.
    std::vector<HitGroup> hit_groups;
    std::vector<NodeId> hit_order;
    // Only wide grids with non-stretch children need independent cell
    // track endpoints. Ordinary grids keep their compact original index.
    std::vector<AlignedGridIndex> aligned_grids;
    std::vector<int> aligned_track_ends;
    std::size_t aligned_count=0;
    mutable bool hit_cached=false;
    mutable int hit_x=0,hit_y=0;
    mutable NodeId hit_result=no_node;
    // Widget state is separate: pure layout nodes retain their 64-byte record.
    std::vector<Widget> widgets;
    struct StyledWidget{NodeId id;WidgetStyle value;};
    // No style fields in the normal Widget record.
    std::vector<StyledWidget> styles;
    // Optional custom traversal order, no additional per-node storage.
    std::vector<NodeId> tab_order_ids;
    std::size_t tab_cursor=0;
    std::vector<RadioSelection> radio_selections;
    std::size_t radio_count=0;
    // Sparse optional strings: normal widgets keep their existing record.
    std::vector<Placeholder> placeholders;
    std::vector<ImageState> images;
    std::vector<UiImagePaint> image_paint;
    std::vector<UiRoundedPaint> rounded_paint;
    std::vector<UiPaint> paint;
    Theme colors;
    font::Handle font_id=0;
    NodeId focus=no_node,hover=no_node,drag=no_node;
    int drag_x=0,drag_scroll=0; // last pointer x and scroll in the displayed frame
    NodeId scroll_drag=no_node;
    int scroll_grab=0,scroll_drag_y=0;
    Handle last_canvas=0;
    std::uint64_t last_revision=0;
    bool redraw=true;
    bool dirty=true,pointer_caret_enabled=false,damage_enabled=false,full_damage=true;
    bool focus_reveal_enabled=false;
    Rect damage{};
    bool multi_damage_enabled=false;
    detail::DamageRegions multi_damage;
    std::uint64_t partial_paints=0,paint_pixels=0,last_paint_pixels=0;
    int width=-1,height=-1;
    std::uint64_t passes=0,hits=0,paint_passes=0,paint_hits=0;

    explicit Tree(Spec root){validate(root);nodes.reserve(1);nodes.push_back(Node{root});aligned_count=aligned(root)?1:0;}
    Rect visible_bounds(NodeId id) const {return visible.empty()?nodes[id].bounds:visible[id];}
    auto scroll_at(NodeId id){
        return std::lower_bound(scroll_states.begin(),scroll_states.end(),id,[](const ScrollState& s,NodeId key){return s.id<key;});
    }
    ScrollState* scroll_state(NodeId id){
        if(scroll_states.empty())return nullptr;
        auto it=scroll_at(id);
        return it==scroll_states.end()||it->id!=id?nullptr:&*it;
    }
    auto virtual_at(NodeId id){
        return std::lower_bound(virtual_states.begin(),virtual_states.end(),id,[](const VirtualRows& s,NodeId key){return s.id<key;});
    }
    VirtualRows* virtual_state(NodeId id){
        auto it=virtual_at(id);return it==virtual_states.end()||it->id!=id?nullptr:&*it;
    }
    bool within(NodeId id,NodeId ancestor)const{
        for(auto current=id;current!=no_node;){
            if(current==ancestor)return true;
            const auto parent=nodes[current].parent_index();if(parent==no_parent)break;current=parent;
        }
        return false;
    }
    static int virtual_extent(int count,int height,int gap){
        if(count<0||count>max_virtual_rows||height<1||height>max_dimension)throw std::runtime_error("Invalid virtual row dimensions.");
        const auto extent=static_cast<std::int64_t>(count)*height+static_cast<std::int64_t>(std::max(0,count-1))*gap;
        if(extent>max_virtual_extent)throw std::runtime_error("Virtual content extent exceeds the bounded UI range.");
        return static_cast<int>(extent);
    }
    void clear_virtual(NodeId id){
        auto it=virtual_at(id);if(it==virtual_states.end()||it->id!=id)return;
        if(focus!=no_node&&within(focus,id))focus=no_node;
        virtual_states.erase(it);if(virtual_states.empty())std::vector<VirtualRows>().swap(virtual_states);
    }
    void configure_virtual(NodeId id,int count,int height){
        const auto& node=get(id);auto* scroll=scroll_state(id);
        if(!scroll)throw std::runtime_error("Virtual rows require a scrollable column.");
        if(!count&&!height){clear_virtual(id);dirty=true;invalidate_all();return;}
        virtual_extent(count,height,node.spec.gap);
        for(const auto& state:virtual_states)if(state.id!=id&&(within(id,state.id)||within(state.id,id)))
            throw std::runtime_error("Virtual columns cannot be nested inside each other.");
        auto it=virtual_at(id);
        if(it!=virtual_states.end()&&it->id==id){
            if(it->count==count&&it->row_height==height)return;
            it->count=count;it->row_height=height;it->first=std::min(it->first,count);
        }else virtual_states.insert(it,{id,count,height,0});
        if(focus!=no_node&&within(focus,id))focus=no_node;
        dirty=true;invalidate_all();
    }
    void configure_scroll(NodeId id,bool enabled){
        auto& n=get(id);
        auto it=scroll_at(id);
        const bool existing=it!=scroll_states.end()&&it->id==id;
        if(existing==enabled)return;
        if(enabled){
            if(n.spec.direction!=Direction::Column)throw std::runtime_error("Only UI columns can scroll.");
            scroll_states.insert(it,{id,0,0});
        }else{
            clear_virtual(id);
            if(it->scrollbar)--bar_count;
            scroll_states.erase(it);
            if(scroll_states.empty()){
                std::vector<Rect>().swap(visible);
                std::vector<UiDamage>().swap(paint_clips);
                std::vector<ScrollState>().swap(scroll_states);
            }
        }
        dirty=true;invalidate_all();
    }
    void configure_scrollbar(NodeId id,bool enabled){
        get(id);auto* s=scroll_state(id);
        if(!s)throw std::runtime_error("UI node is not scrollable.");
        if(s->scrollbar==enabled)return;
        s->scrollbar=enabled;
        if(enabled)++bar_count;else --bar_count;
        dirty=true;invalidate_all();
    }
    static int gutter(const ScrollState& s,int width,int height){
        return s.scrollbar&&s.maximum>0&&width>1&&height>0?std::min(12,width-1):0;
    }
    ScrollbarInfo bar_geometry(const ScrollState& s) const {
        const auto& n=nodes[s.id];const auto b=n.bounds;
        const int px=std::min(n.spec.padding,b.width/2),py=std::min(n.spec.padding,b.height/2);
        const int cw=b.width-2*px,ch=b.height-2*py,w=gutter(s,cw,ch);
        if(!w)return {};
        const Rect track{b.x+px+cw-w,b.y+py,w,ch};
        const int height=std::clamp(static_cast<int>(
            static_cast<std::int64_t>(ch)*ch/(static_cast<std::int64_t>(ch)+s.maximum)),std::min(8,ch),ch);
        const int travel=ch-height;
        const int top=static_cast<int>((static_cast<std::int64_t>(s.offset)*travel+s.maximum/2)/s.maximum);
        return {track,{track.x,track.y+top,track.width,height}};
    }
    void invalidate_all(){redraw=true;full_damage=true;damage={};multi_damage.reset();}
    void mark_damage(Rect b){
        if(full_damage)return;
        damage=unite(damage,b);
        if(multi_damage_enabled&&!multi_damage.add({b.x,b.y,b.width,b.height},width,height))invalidate_all();
    }
    void invalidate(NodeId id){
        if(id==no_node)return;
        if(!dirty&&!visible.empty()&&id<nodes.size()){
            const auto clipped=visible_bounds(id);
            if(!clipped.width||!clipped.height)return;
        }
        redraw=true;
        if(!damage_enabled||full_damage)return;
        if(dirty||id>=nodes.size()){invalidate_all();return;}
        mark_damage(visible_bounds(id));
    }
    void invalidate_transition(NodeId old,NodeId current){
        if(old!=current){invalidate(old);invalidate(current);}
    }
    Node& get(NodeId id){
        if(id>=nodes.size())throw std::runtime_error("Invalid UI node.");
        return nodes[id];
    }
    NodeId add(NodeId parent,Spec s){
        validate(s);
        if(get(parent).spec.direction==Direction::Leaf)
            throw std::runtime_error("A leaf cannot contain UI nodes.");
        if(nodes.size()>=max_nodes)throw std::runtime_error("UI tree node capacity exceeded.");
        const auto child=static_cast<NodeId>(nodes.size());
        // Reserve explicitly before insertion instead of relying on the
        // standard library's implicit growth (e.g. MSVC can grow past the
        // logical 8192-node limit). Preserve geometric growth and stable
        // IDs, while limiting the requested retained node storage.
        if(nodes.size()==nodes.capacity())
            nodes.reserve(std::min(max_nodes,nodes.capacity()*2));
        nodes.push_back(Node{s});
        nodes.back().parent_flags=static_cast<std::uint16_t>(parent);
        auto& p=nodes[parent];
        if(p.last!=no_node)nodes[p.last].next=child;
        else p.first=child;
        p.last=child;++p.children;dirty=true;if(aligned(s))++aligned_count;
        return child;
    }
    bool reorder(NodeId id,NodeId before){
        auto& child=get(id);
        const auto parent=child.parent_index();
        if(id==0||parent==no_parent)throw std::runtime_error("Cannot reorder the UI root.");
        auto& p=nodes[parent];
        if(before!=no_node&&get(before).parent_index()!=parent)
            throw std::runtime_error("UI reorder target must be a sibling.");
        if(before==id||child.next==before)return false;
        if(virtual_state(parent))throw std::runtime_error("Cannot reorder direct virtual row slots.");
        NodeId previous=no_node,before_previous=no_node,last=no_node;
        for(auto current=p.first;current!=no_node;current=nodes[current].next){
            if(current==id)previous=last;
            if(current==before)before_previous=last;
            last=current;
        }
        // All checks complete before changing links. Parents still have
        // smaller IDs than every child, so the hot layout loops are intact.
        if(previous==no_node)p.first=child.next;else nodes[previous].next=child.next;
        if(p.last==id)p.last=previous;
        if(before==no_node){
            if(p.last!=no_node)nodes[p.last].next=id;else p.first=id;
            p.last=id;child.next=no_node;
        }else{
            child.next=before;
            if(before_previous==no_node)p.first=id;else nodes[before_previous].next=id;
        }
        drag=scroll_drag=no_node;dirty=true;invalidate_all();return true;
    }
    bool set_tab_order(std::span<const NodeId> order){
        if(order.size()>nodes.size())throw std::runtime_error("UI tab order exceeds node count.");
        std::bitset<max_nodes> seen;
        for(auto id:order){
            get(id);
            if(seen.test(id))throw std::runtime_error("UI tab order contains a duplicate node.");
            seen.set(id);
        }
        if(std::equal(order.begin(),order.end(),tab_order_ids.begin(),tab_order_ids.end()))return false;
        if(order.empty())std::vector<NodeId>().swap(tab_order_ids);
        else tab_order_ids.assign(order.begin(),order.end());
        tab_cursor=0;return true;
    }
    auto widget_at(NodeId id) {
        return std::lower_bound(widgets.begin(),widgets.end(),id,[](const Widget& w,NodeId key){return w.id<key;});
    }
    void validate_set(NodeId id,Spec s){
        validate(s);
        auto& node=get(id);
        if(s.direction!=Direction::Column&&scroll_state(id))throw std::runtime_error("Disable scrolling before changing a column direction.");
        if(auto* v=virtual_state(id))virtual_extent(v->count,v->row_height,s.gap);
        const auto existing=widget_at(id);
        if(s.direction!=Direction::Leaf&&existing!=widgets.end()&&existing->id==id&&existing->spec.kind!=WidgetKind::Panel)
            throw std::runtime_error("Only panels can be container widgets.");
        if(s.direction==Direction::Leaf&&node.children)
            throw std::runtime_error("A node with children cannot become a leaf.");
    }
    bool apply_set(Node& node,Spec s){
        if(node.spec==s)return false;
        if(aligned(node.spec)&&!aligned(s))--aligned_count;
        if(!aligned(node.spec)&&aligned(s))++aligned_count;
        node.spec=s;dirty=true;
        return true;
    }
    void set(NodeId id,Spec s){
        validate_set(id,s);apply_set(nodes[id],s);
    }
    bool set_alignment(NodeId id,Alignment x,Alignment y){
        auto s=get(id).spec;const auto old=s;
        s.align_x=Spec::alignment_bits(x);s.align_y=Spec::alignment_bits(y);
        set(id,s);return s!=old;
    }
    bool set_shown(NodeId id,bool shown){return set_shown(get(id),shown);}
    bool set_shown(Node& n,bool shown){
        if(n.own_hidden()==!shown)return false;
        n.set_own_hidden(!shown);
        if(shown)--hidden_count;else ++hidden_count;
        dirty=true;invalidate_all();return true;
    }
    void require_layout() const {
        if(dirty||width<0)throw std::runtime_error("UI layout is dirty; call gfx_ui_layout first.");
    }
    bool layout(int w,int h){
        if(w<0||h<0||w>max_dimension||h>max_dimension)
            throw std::runtime_error("UI viewport dimensions require 0..4096.");
        if(!dirty&&w==width&&h==height){++hits;return false;}
        // Choose once per layout, not once per node or child. The ordinary
        // tree keeps its original tight loops and needs no clip lookups.
        if(hidden_count){
            if(scroll_states.empty())return layout_impl<false,false,true>(w,h);
            return focus_reveal_enabled?layout_impl<true,true,true>(w,h):layout_impl<true,false,true>(w,h);
        }
        if(scroll_states.empty())return layout_impl<false,false,false>(w,h);
        return focus_reveal_enabled?layout_impl<true,true,false>(w,h):layout_impl<true,false,false>(w,h);
    }
    template<bool WithHidden> void measure_grid(Node& n){
        std::array<int,max_grid_columns> widths{};
        int row_height=0,height=0,count=0,column=0;
        const int columns=n.spec.columns;
        for(auto child=n.first;child!=no_node;child=nodes[child].next){
            const auto& c=nodes[child];
            if constexpr(WithHidden)if(c.own_hidden())continue;
            widths[column]=std::max(widths[column],c.measured_width);
            row_height=std::max(row_height,c.measured_height);
            ++count;
            if(++column==columns){height+=row_height;row_height=0;column=0;}
        }
        height+=row_height;
        const int used=std::min(columns,count),rows=(count+columns-1)/columns;
        int width=0;
        for(int i=0;i<used;++i)width+=widths[i];
        if(count){width+=(used-1)*n.spec.gap+2*n.spec.padding;height+=(rows-1)*n.spec.gap+2*n.spec.padding;}
        n.measured_width=std::max(n.spec.min_width,width);n.measured_height=std::max(n.spec.min_height,height);
        if constexpr(WithHidden)if(n.own_hidden())n.measured_width=n.measured_height=0;
    }
    template<bool WithScroll,bool TrackReveal,bool WithHidden> void layout_grid(NodeId id,Node& n){
        // Stack-only bounded scratch, reused by each individual grid.
        // No retained per-cell object, no separate child node allocations.
        std::array<GridTrack,max_grid_columns> columns{};
        std::array<GridTrack,max_nodes> rows;
        int count=0,col=0,row=0;
        bool has_alignment=false;
        const int configured=n.spec.columns;
        for(auto child=n.first;child!=no_node;child=nodes[child].next){
            const auto& c=nodes[child];
            if constexpr(WithHidden)if(c.own_hidden())continue;
            if(aligned_count&&aligned(c.spec))has_alignment=true;
            if(col==0)rows[row].size=0;
            columns[col].size=std::max(columns[col].size,c.measured_width);
            rows[row].size=std::max(rows[row].size,c.measured_height);
            ++count;if(++col==configured){col=0;++row;}
        }
        const int used=std::min(configured,count),row_count=(count+configured-1)/configured;
        const bool indexed=n.children>=hit_index_threshold;
        if(indexed){
            // Uniform intrinsic tracks produce exact proportional pixel
            // boundaries, enabling arithmetic lookup without two searches.
            const auto uniform=[](const GridTrack* tracks,int n){
                for(int i=1;i<n;++i)if(tracks[i].size!=tracks[0].size)return false;
                return n>0;
            };
            const auto flags=static_cast<std::uint16_t>(count|(has_alignment?grid_aligned:0)|
                (uniform(columns.data(),used)?grid_uniform_x:0)|(uniform(rows.data(),row_count)?grid_uniform_y:0));
            hit_groups.push_back({id,static_cast<std::uint16_t>(hit_order.size()),flags});
        }
        const auto b=n.bounds;
        const int px=std::min(n.spec.padding,b.width/2),py=std::min(n.spec.padding,b.height/2);
        arrange_grid_tracks(columns.data(),used,b.x+px,b.width-2*px,n.spec.gap);
        arrange_grid_tracks(rows.data(),row_count,b.y+py,b.height-2*py,n.spec.gap);
        if(indexed&&has_alignment){
            aligned_grids.push_back({id,static_cast<std::uint16_t>(aligned_track_ends.size())});
            for(int i=0;i<used;++i)aligned_track_ends.push_back(columns[i].start+columns[i].size);
            for(int i=0;i<row_count;++i)aligned_track_ends.push_back(rows[i].start+rows[i].size);
        }
        col=0;row=0;
        for(auto child=n.first;child!=no_node;child=nodes[child].next){
            auto& c=nodes[child];
            if constexpr(WithHidden){
                c.set_effective_hidden(c.own_hidden());
                if(c.own_hidden()){
                    c.bounds={};if constexpr(WithScroll)visible[child]={};
                    if constexpr(TrackReveal)c.set_reveal_blocked(true);
                    continue;
                }
            }
            auto x=columns[col],y=rows[row];
            if(++col==configured){col=0;++row;}
            if(has_alignment){x=align_track(x,c.measured_width,c.spec.align_x);y=align_track(y,c.measured_height,c.spec.align_y);}
            c.bounds={x.start,y.start,x.size,y.size};
            if(indexed)hit_order.push_back(child);
            if constexpr(WithScroll)visible[child]=intersection(visible[id],c.bounds);
            if constexpr(TrackReveal)c.set_reveal_blocked(n.reveal_blocked()||!x.size||!y.size);
        }
    }
    template<bool WithScroll,bool TrackReveal,bool WithHidden> bool layout_impl(int w,int h){
        drag=scroll_drag=no_node; // geometry changes invalidate the old pointer capture
        // Bottom-up measurement. Parent IDs always precede their children.
        std::size_t group_count=0,index_count=0,scroll_index=scroll_states.size(),aligned_groups=0,aligned_ends=0;
        for(std::size_t i=nodes.size();i-->0;){
            auto& n=nodes[i];const bool row=n.spec.direction==Direction::Row;
            if(n.children>=hit_index_threshold){++group_count;index_count+=n.children;}
            if(n.spec.direction==Direction::Grid){
                if(aligned_count&&n.children>=hit_index_threshold){
                    for(auto child=n.first;child!=no_node;child=nodes[child].next)if(aligned(nodes[child].spec)){
                        ++aligned_groups;aligned_ends+=2u*n.children;break;
                    }
                }
                measure_grid<WithHidden>(n);continue;
            }
            int along=0,across=0;
            unsigned child_count=WithHidden?0:n.children;
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                const auto& c=nodes[child];
                if constexpr(WithHidden){if(c.own_hidden())continue;++child_count;}
                along+=row?c.measured_width:c.measured_height;
                across=std::max(across,row?c.measured_height:c.measured_width);
            }
            if(child_count){
                along+=static_cast<int>(child_count-1)*n.spec.gap+2*n.spec.padding;
                across+=2*n.spec.padding;
            }
            n.measured_width=std::max(n.spec.min_width,row?along:across);
            n.measured_height=std::max(n.spec.min_height,row?across:along);
            if constexpr(WithScroll){
                if(scroll_index&&scroll_states[scroll_index-1].id==i){
                    --scroll_index;n.measured_height=n.spec.min_height;
                }
            }
            if constexpr(WithHidden)if(n.own_hidden())n.measured_width=n.measured_height=0;
        }
        // Reserve before changing any rectangles, so allocation failure
        // leaves the previous completed layout and hit index usable.
        if(group_count>hit_groups.capacity())
            hit_groups.reserve(std::min(max_nodes/hit_index_threshold,std::max(group_count,hit_groups.capacity()*2)));
        if(index_count>hit_order.capacity())
            hit_order.reserve(std::min(max_nodes,std::max(index_count,hit_order.capacity()*2)));
        if(aligned_groups>aligned_grids.capacity())aligned_grids.reserve(aligned_groups);
        if(aligned_ends>aligned_track_ends.capacity())aligned_track_ends.reserve(aligned_ends);
        if(!aligned_groups){
            if(aligned_grids.capacity())std::vector<AlignedGridIndex>().swap(aligned_grids);
            if(aligned_track_ends.capacity())std::vector<int>().swap(aligned_track_ends);
        }else{aligned_grids.clear();aligned_track_ends.clear();}
        if constexpr(WithScroll)visible.resize(nodes.size());
        hit_groups.clear();hit_order.clear();hit_cached=false;
        nodes[0].bounds={0,0,w,h};
        if constexpr(WithHidden){
            nodes[0].set_effective_hidden(nodes[0].own_hidden());
            if(nodes[0].effective_hidden())nodes[0].bounds={};
        }
        if constexpr(WithScroll)visible[0]=nodes[0].bounds;
        if constexpr(TrackReveal)nodes[0].set_reveal_blocked(!nodes[0].bounds.width||!nodes[0].bounds.height);
        // Top-down layout. Ordinary children shrink within their parent;
        // scroll columns preserve content heights and clip descendants.
        scroll_index=0;
        for(auto& n:nodes){
            const auto id=static_cast<NodeId>(&n-nodes.data());
            ScrollState* scrolling=nullptr;
            if constexpr(WithScroll){
                if(scroll_index<scroll_states.size()&&scroll_states[scroll_index].id==id)
                    scrolling=&scroll_states[scroll_index++];
            }
            if constexpr(WithHidden){
                if(n.effective_hidden()){
                    if(scrolling)scrolling->offset=scrolling->maximum=0;
                    for(auto child=n.first;child!=no_node;child=nodes[child].next){
                        auto& c=nodes[child];c.bounds={};c.set_effective_hidden(true);
                        if constexpr(WithScroll)visible[child]={};
                        if constexpr(TrackReveal)c.set_reveal_blocked(true);
                    }
                    continue;
                }
            }
            if constexpr(WithScroll){
                if(scrolling&&!virtual_states.empty())if(auto* v=virtual_state(id)){
                    const auto b=n.bounds;
                    const int px=std::min(n.spec.padding,b.width/2),py=std::min(n.spec.padding,b.height/2);
                    const int cw=b.width-2*px,ch=b.height-2*py;
                    scrolling->maximum=std::max(0,virtual_extent(v->count,v->row_height,n.spec.gap)-ch);
                    scrolling->offset=std::clamp(scrolling->offset,0,scrolling->maximum);
                    const int cross=cw-gutter(*scrolling,cw,ch);
                    const auto clipping=intersection(visible[id],{b.x+px,b.y+py,cross,ch});
                    const bool indexed=n.children>=hit_index_threshold;
                    if(indexed)hit_groups.push_back({id,static_cast<std::uint16_t>(hit_order.size())});
                    const int stride=v->row_height+n.spec.gap;
                    int logical=v->first;
                    for(auto child=n.first;child!=no_node;child=nodes[child].next,++logical){
                        auto& c=nodes[child];
                        if(indexed)hit_order.push_back(child);
                        if constexpr(WithHidden)c.set_effective_hidden(c.own_hidden());
                        const bool active=logical<v->count&&(!WithHidden||!c.own_hidden());
                        // Inactive tail slots share the end position: preserve
                        // sorted end coordinates for wide sibling hit search.
                        const int y=b.y+py+std::min(logical,v->count)*stride-scrolling->offset;
                        const auto x=active&&aligned_count?align_track({b.x+px,cross},c.measured_width,c.spec.align_x):GridTrack{b.x+px,cross};
                        c.bounds={x.start,y,active?x.size:0,active?v->row_height:0};
                        visible[child]=active?intersection(clipping,c.bounds):Rect{};
                        if constexpr(TrackReveal)c.set_reveal_blocked(n.reveal_blocked()||!active||!c.bounds.width||!ch);
                    }
                    continue;
                }
            }
            if(!n.children){if(scrolling)scrolling->offset=scrolling->maximum=0;continue;}
            if(n.spec.direction==Direction::Grid){layout_grid<WithScroll,TrackReveal,WithHidden>(id,n);continue;}
            const bool row=n.spec.direction==Direction::Row;
            const bool indexed=n.children>=hit_index_threshold;
            if(indexed)hit_groups.push_back({static_cast<NodeId>(&n-nodes.data()),static_cast<std::uint16_t>(hit_order.size())});
            const auto b=n.bounds;
            const int px=std::min(n.spec.padding,b.width/2),py=std::min(n.spec.padding,b.height/2);
            const int cw=b.width-2*px,ch=b.height-2*py;
            const int main=row?cw:ch;
            int cross=row?ch:cw;
            std::int64_t wanted=0,weights=0;
            unsigned child_count=WithHidden?0:n.children;
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                const auto& c=nodes[child];
                if constexpr(WithHidden){if(c.own_hidden())continue;++child_count;}
                wanted+=row?c.measured_width:c.measured_height;weights+=c.spec.weight;
            }
            const int gap=child_count>1?(scrolling?n.spec.gap:std::min(n.spec.gap,main/static_cast<int>(child_count-1))):0;
            const int gaps=child_count?gap*static_cast<int>(child_count-1):0;
            const int content=scrolling?static_cast<int>(std::max<std::int64_t>(main,wanted+gaps)):main;
            const int avail=content-gaps;
            if(scrolling){
                scrolling->maximum=content-main;
                scrolling->offset=std::clamp(scrolling->offset,0,scrolling->maximum);
                cross-=gutter(*scrolling,cw,ch);
            }
            Rect clipping{};
            if constexpr(WithScroll)
                clipping=scrolling?intersection(visible[id],{b.x+px,b.y+py,cross,ch}):visible[id];
            const bool shrink=wanted>avail;
            const int extra=shrink?0:avail-static_cast<int>(wanted);
            std::int64_t prefix=0,distributed=0;
            int cursor=row?b.x+px:b.y+py-(scrolling?scrolling->offset:0);
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                auto& c=nodes[child];
                if constexpr(WithHidden){
                    c.set_effective_hidden(c.own_hidden());
                    if(c.own_hidden()){
                        // Keep zero-size entries ordered in the wide-child
                        // hit index, but give them no extent, weight or gap.
                        c.bounds=row?Rect{cursor,b.y+py,0,0}:Rect{b.x+px,cursor,0,0};
                        if(indexed)hit_order.push_back(child);
                        if constexpr(WithScroll)visible[child]={};
                        if constexpr(TrackReveal)c.set_reveal_blocked(true);
                        continue;
                    }
                }
                const int intrinsic=row?c.measured_width:c.measured_height;
                int extent=intrinsic;
                if(shrink){
                    prefix+=intrinsic;
                    const auto next=prefix*avail/wanted;
                    extent=static_cast<int>(next-distributed);distributed=next;
                }else if(weights){
                    prefix+=c.spec.weight;
                    const auto next=prefix*extra/weights;
                    extent+=static_cast<int>(next-distributed);distributed=next;
                }
                if(aligned_count){
                    const auto track=row?align_track({b.y+py,cross},c.measured_height,c.spec.align_y):
                                         align_track({b.x+px,cross},c.measured_width,c.spec.align_x);
                    c.bounds=row?Rect{cursor,track.start,extent,track.size}:Rect{track.start,cursor,track.size,extent};
                }else c.bounds=row?Rect{cursor,b.y+py,extent,cross}:Rect{b.x+px,cursor,cross,extent};
                if(indexed)hit_order.push_back(child);
                if constexpr(WithScroll)visible[child]=intersection(clipping,c.bounds);
                if constexpr(TrackReveal){
                    // Only the opt-in layout specialization maintains the
                    // impossible-subtree bit; ordinary scrolling has no
                    // extra branch or write in its per-child loop.
                    c.set_reveal_blocked(n.reveal_blocked()||!c.bounds.width||!c.bounds.height||
                        (scrolling&&(!cross||!ch)));
                }
                cursor+=extent+gap;
            }
        }
        width=w;height=h;dirty=false;
        if constexpr(WithScroll||WithHidden){
            // An old hover must not survive a viewport movement. The
            // next pointer poll restores hover using the new geometry.
            hover=no_node;
        }else if(hover!=no_node&&!interactive(hover)){
            hover=no_node;
        }
        // Ordinary responsive layouts can also collapse a control to
        // an empty rectangle. Do not resurrect its keyboard focus on a
        // later expansion; preserve focus on still-interactive controls.
        if(focus!=no_node&&!interactive(focus))focus=no_node;
        invalidate_all();++passes;return true;
    }
    // Changing one scroll offset preserves all measured sizes, child
    // order, scroll maxima and reveal feasibility. Walk only the affected
    // subtree (intrusive child/parent links, no stack or allocation),
    // translating raw rectangles and rebuilding clipped visibility.
    bool translate_scroll_subtree(NodeId root,int displacement){
        if(dirty||root==no_node||!displacement||visible.empty())return false;
        drag=scroll_drag=no_node;hit_cached=false;
        NodeId current=root;
        for(;;){
            auto& n=nodes[current];
            if(n.first!=no_node&&(!hidden_count||!n.effective_hidden())){
                auto clip=visible[current];
                if(auto* state=scroll_state(current)){
                    const auto b=n.bounds;
                    const int px=std::min(n.spec.padding,b.width/2),py=std::min(n.spec.padding,b.height/2);
                    const int cw=b.width-2*px,ch=b.height-2*py;
                    clip=intersection(clip,{b.x+px,b.y+py,cw-gutter(*state,cw,ch),ch});
                }
                for(auto child=n.first;child!=no_node;child=nodes[child].next){
                    auto& c=nodes[child];c.bounds.y-=displacement;
                    visible[child]=hidden_count&&c.effective_hidden()?Rect{}:intersection(clip,c.bounds);
                }
                current=n.first;continue;
            }
            // Descendants of an effectively hidden node have the canonical
            // zero rectangle from full layout; do not translate them.
            while(current!=root&&nodes[current].next==no_node)current=nodes[current].parent_index();
            if(current==root)break;
            current=nodes[current].next;
        }
        hover=no_node;
        if(focus!=no_node&&!interactive(focus))focus=no_node;
        invalidate_all();++passes;return true;
    }
    // Offset-only changes cannot change geometry outside the affected
    // scroll viewport(s). Preserve existing damage and old focus/hover
    // appearance. Single-offset changes retain the measurement/hit index.
    void relayout_scroll(Rect affected,NodeId moved=no_node,int displacement=0){
        const auto recompute=[&]{
            if(!translate_scroll_subtree(moved,displacement)){dirty=true;layout(width,height);}
        };
        if(!damage_enabled||full_damage||dirty){recompute();return;}
        const auto old_damage=damage;const auto old_multi=multi_damage;
        const bool old_redraw=redraw;
        const auto old_hover=hover,old_focus=focus;
        const Rect hover_rect=old_hover==no_node?Rect{}:visible_bounds(old_hover);
        const Rect focus_rect=old_focus==no_node?Rect{}:visible_bounds(old_focus);
        recompute();
        full_damage=false;damage=old_damage;multi_damage=old_multi;redraw=old_redraw;mark_damage(affected);
        if(old_hover!=hover){mark_damage(hover_rect);invalidate(hover);}
        if(old_focus!=focus){mark_damage(focus_rect);invalidate(focus);}
        if(damage.width&&damage.height)redraw=true;
    }
    bool set_virtual_start(NodeId id,int first){
        get(id);auto* v=virtual_state(id);if(!v)throw std::runtime_error("UI column has no virtual rows.");
        if(first<0||first>v->count)throw std::runtime_error("Virtual first index is out of range.");
        if(first==v->first)return false;
        const bool ready=!dirty&&width>=0;
        const int old=v->first,slots=nodes[id].children,stride=v->row_height+nodes[id].spec.gap;
        if(focus!=no_node&&within(focus,id))focus=no_node;
        v->first=first;
        if(ready){
            const bool all_active=old+slots<=v->count&&first+slots<=v->count;
            relayout_scroll(visible_bounds(id),all_active?id:no_node,(old-first)*stride);
        }else{dirty=true;invalidate_all();}
        return true;
    }
    VirtualRange visible_virtual_range(NodeId id){
        require_layout();auto& node=get(id);auto* v=virtual_state(id);auto* scroll=scroll_state(id);
        if(!v||!scroll)throw std::runtime_error("UI column has no virtual rows.");
        const int stride=v->row_height+node.spec.gap;
        const int ch=node.bounds.height-2*std::min(node.spec.padding,node.bounds.height/2);
        const int first=std::min(v->count,scroll->offset/stride);
        if(!ch)return {first,first};
        return {first,std::min(v->count,(scroll->offset+ch+stride-1)/stride)};
    }
    bool scroll_virtual_to(NodeId id,int index,VirtualAlign align){
        require_layout();auto& node=get(id);auto* v=virtual_state(id);auto* scroll=scroll_state(id);
        if(!v||!scroll)throw std::runtime_error("UI column has no virtual rows.");
        if(index<0||index>=v->count)throw std::runtime_error("Virtual logical row is out of range.");
        const int viewport=node.bounds.height-2*std::min(node.spec.padding,node.bounds.height/2);
        if(viewport<=0)return false;
        const int first=index*(v->row_height+node.spec.gap),last=first+v->row_height;
        const int offset=scroll->offset;
        int desired=offset;
        switch(align){
            case VirtualAlign::Start:desired=first;break;
            case VirtualAlign::Center:desired=first+(v->row_height-viewport)/2;break;
            case VirtualAlign::End:desired=last-viewport;break;
            case VirtualAlign::Nearest:
                if(v->row_height>viewport){
                    if(first>offset)desired=first;
                    else if(last<offset+viewport)desired=last-viewport;
                }else{
                    if(first<offset)desired=first;
                    else if(last>offset+viewport)desired=last-viewport;
                }
                break;
            default:throw std::runtime_error("Invalid virtual row alignment.");
        }
        desired=std::clamp(desired,0,scroll->maximum);
        if(desired==offset)return false;
        scroll->offset=desired;
        relayout_scroll(visible_bounds(id),id,desired-offset);
        return true;
    }
    int logical_virtual_index(NodeId id,NodeId descendant){
        get(id);get(descendant);auto* v=virtual_state(id);if(!v)throw std::runtime_error("UI column has no virtual rows.");
        if(descendant==id||!within(descendant,id))return -1;
        auto child=descendant;
        while(nodes[child].parent_index()!=id)child=nodes[child].parent_index();
        int logical=v->first;
        for(auto slot=nodes[id].first;slot!=no_node;slot=nodes[slot].next,++logical)
            if(slot==child)return logical<v->count?logical:-1;
        return -1;
    }
    // Enabling keyboard reveal after a completed layout may need the
    // impossible-subtree bits immediately. Refresh once using the existing
    // geometry, without relayout, focus/hover changes or new storage.
    void configure_focus_reveal(bool enabled){
        if(focus_reveal_enabled==enabled)return;
        focus_reveal_enabled=enabled;
        if(!enabled||dirty||width<0||scroll_states.empty())return;
        nodes[0].set_reveal_blocked(!width||!height);
        std::size_t si=0;
        for(NodeId id=0;id<nodes.size();++id){
            auto& n=nodes[id];bool blocked=n.reveal_blocked();
            if(si<scroll_states.size()&&scroll_states[si].id==id){
                const auto& s=scroll_states[si++];
                const int cw=n.bounds.width-2*std::min(n.spec.padding,n.bounds.width/2);
                const int ch=n.bounds.height-2*std::min(n.spec.padding,n.bounds.height/2);
                blocked=blocked||!ch||cw-gutter(s,cw,ch)==0;
            }
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                auto& c=nodes[child];
                c.set_reveal_blocked(blocked||!c.bounds.width||!c.bounds.height);
            }
        }
    }
    struct RevealPlan {bool possible=false,changed=false;};
    // Walk the actual parent chain, carrying the fragment still visible
    // through inner viewports. Inner scroll changes translate that fragment
    // but not the outer ancestor bounds in the existing layout.
    RevealPlan calculate_reveal(NodeId id,bool apply){
        const auto b=nodes[id].bounds;
        if(!b.width||!b.height)return {};
        std::int64_t left=b.x,right=left+b.width,top=b.y,bottom=top+b.height;
        bool changed=false;
        for(auto parent=nodes[id].parent_index();parent!=no_parent;parent=nodes[parent].parent_index()){
            const auto& n=nodes[parent];const auto raw=n.bounds;
            Rect viewport=raw;
            if(auto* s=scroll_state(parent)){
                const int px=std::min(n.spec.padding,raw.width/2),py=std::min(n.spec.padding,raw.height/2);
                const int cw=raw.width-2*px,ch=raw.height-2*py;
                viewport={raw.x+px,raw.y+py,cw-gutter(*s,cw,ch),ch};
                if(!viewport.width||!viewport.height)return {};
                const std::int64_t view_top=viewport.y,view_bottom=view_top+viewport.height;
                std::int64_t delta=0;
                if(bottom-top>viewport.height||top<view_top)delta=top-view_top;
                else if(bottom>view_bottom)delta=bottom-view_bottom;
                const int next=static_cast<int>(std::clamp<std::int64_t>(
                    static_cast<std::int64_t>(s->offset)+delta,0,s->maximum));
                const auto displacement=static_cast<std::int64_t>(next)-s->offset;
                if(displacement){
                    changed=true;top-=displacement;bottom-=displacement;
                    if(apply)s->offset=next;
                }
            }
            // A non-scrollable ancestor may intrinsically clip the node.
            // In either case, only the fragment surviving this ancestor
            // can be revealed by the next outer scroll viewport.
            left=std::max(left,static_cast<std::int64_t>(viewport.x));
            right=std::min(right,static_cast<std::int64_t>(viewport.x)+viewport.width);
            top=std::max(top,static_cast<std::int64_t>(viewport.y));
            bottom=std::min(bottom,static_cast<std::int64_t>(viewport.y)+viewport.height);
            if(left>=right||top>=bottom)return {};
        }
        return {true,changed};
    }
    bool reveal(NodeId id){
        require_layout();get(id);
        if(scroll_states.empty()||(focus_reveal_enabled&&nodes[id].reveal_blocked()))return false;
        // Preflight the complete ancestor path without allocation or
        // mutation; an intrinsically clipped target cannot move a subset
        // of viewports. Only after a feasible change do the second walk
        // and perform one normal layout (including capture invalidation).
        const auto plan=calculate_reveal(id,false);
        if(!plan.possible||!plan.changed)return false;
        calculate_reveal(id,true);
        dirty=true;layout(width,height);return true;
    }
    template<bool WithScroll> NodeId query_hit(int x,int y) const {
        if(!contains(nodes[0].bounds,x,y))return no_node;
        const auto bounds=[&](NodeId id){
            if constexpr(WithScroll)return visible[id];
            else return nodes[id].bounds;
        };
        // The old reverse scan remains ideal for small/narrow trees, and
        // recently added visible leaves can be returned directly.
        const std::size_t lower=hit_groups.empty()?0:nodes.size()-std::min<std::size_t>(nodes.size(),8);
        for(std::size_t i=nodes.size();i-->lower;)
            if(contains(bounds(static_cast<NodeId>(i)),x,y))return static_cast<NodeId>(i);
        // Children are disjoint along the main axis; visible bounds are
        // clipped to their parents. Descending the unique containing child gives the same
        // deepest hit as the old reverse-ID scan, regardless of append order.
        NodeId current=0;
        while(nodes[current].children){
            const auto& parent=nodes[current];
            const bool row=parent.spec.direction==Direction::Row;
            const int coordinate=row?x:y;
            NodeId child=no_node;
            if(parent.spec.direction==Direction::Grid){
                if(parent.children>=hit_index_threshold){
                    const auto group=std::lower_bound(hit_groups.begin(),hit_groups.end(),current,
                        [](const HitGroup& g,NodeId id){return g.parent<id;});
                    const int count=group->count&grid_count_mask,cols=parent.spec.columns;
                    const int rows=(count+cols-1)/cols,used=std::min(count,cols);
                    if(group->count&grid_aligned){
                        const auto tracks=std::lower_bound(aligned_grids.begin(),aligned_grids.end(),current,
                            [](const AlignedGridIndex& entry,NodeId key){return entry.parent<key;});
                        const auto xs=aligned_track_ends.begin()+tracks->offset,ys=xs+used;
                        const auto col=std::upper_bound(xs,ys,x)-xs;
                        const auto row=std::upper_bound(ys,ys+rows,y)-ys;
                        const auto index=row*cols+col;
                        if(col<used&&row<rows&&index<count&&contains(bounds(hit_order[group->offset+index]),x,y))
                            child=hit_order[group->offset+index];
                    }else{
                    // For uniform tracks, start(i)=floor(i*(extent+gap)/n)
                    // relative to padded origin. Invert that integer floor
                    // exactly, including zero-size cells and rounding.
                    const auto uniform_track=[](int coordinate,int origin,int extent,int n,int requested_gap){
                        const int relative=coordinate-origin;
                        if(relative<0||relative>=extent||n<=0)return n;
                        const int gap=n>1?std::min(requested_gap,extent/(n-1)):0;
                        return static_cast<int>(((static_cast<std::int64_t>(relative)+1)*n-1)/(extent+gap));
                    };
                    const auto p=parent.bounds;
                    const int px=std::min(parent.spec.padding,p.width/2),py=std::min(parent.spec.padding,p.height/2);
                    int lo=0,hi=rows;
                    if(group->count&grid_uniform_y)
                        lo=uniform_track(y,p.y+py,p.height-2*py,rows,parent.spec.gap);
                    else while(lo<hi){const int mid=lo+(hi-lo)/2;const auto b=nodes[hit_order[group->offset+mid*cols]].bounds;
                        if(y<b.y+b.height)hi=mid;else lo=mid+1;}
                    const int start=lo*cols;
                    if(start<count){
                        int a=start,b=std::min(count,start+cols);
                        if(group->count&grid_uniform_x)
                            a=start+uniform_track(x,p.x+px,p.width-2*px,used,parent.spec.gap);
                        else while(a<b){const int mid=a+(b-a)/2;const auto rect=nodes[hit_order[group->offset+mid]].bounds;
                            if(x<rect.x+rect.width)b=mid;else a=mid+1;}
                        if(a<std::min(count,start+cols)&&contains(bounds(hit_order[group->offset+a]),x,y))
                            child=hit_order[group->offset+a];
                    }
                    }
                }else{
                    for(auto id=parent.first;id!=no_node;id=nodes[id].next)
                        if(contains(bounds(id),x,y)){child=id;break;}
                }
            }else if(parent.children>=hit_index_threshold){
                const auto group=std::lower_bound(hit_groups.begin(),hit_groups.end(),current,
                    [](const HitGroup& g,NodeId id){return g.parent<id;});
                const auto first=hit_order.begin()+group->offset,last=first+parent.children;
                // End positions are non-decreasing, including zero-size
                // siblings. A coordinate in a gap fails the final bounds check.
                const auto it=std::upper_bound(first,last,coordinate,[&](int value,NodeId id){
                    const auto b=nodes[id].bounds;
                    return value<(row?b.x+b.width:b.y+b.height);
                });
                if(it!=last&&contains(bounds(*it),x,y))child=*it;
            }else{
                for(auto id=parent.first;id!=no_node;id=nodes[id].next){
                    const auto b=nodes[id].bounds;
                    if(contains(bounds(id),x,y)){child=id;break;}
                    if(coordinate<(row?b.x:b.y))break;
                }
            }
            if(child==no_node)break;
            current=child;
        }
        return current;
    }
    NodeId hit(int x,int y) const {
        require_layout();
        if(hit_cached&&hit_x==x&&hit_y==y)return hit_result;
        hit_result=visible.empty()?query_hit<false>(x,y):query_hit<true>(x,y);hit_x=x;hit_y=y;hit_cached=true;
        return hit_result;
    }
    static bool focusable(const Widget& w){
        return w.spec.enabled&&
            (w.spec.kind==WidgetKind::Button||toggle_kind(w.spec.kind)||exclusive_kind(w.spec.kind)||w.spec.kind==WidgetKind::TextField||keyboard_number_kind(w.spec.kind));
    }
    bool interactive(const Widget& w) const {
        const auto b=visible_bounds(w.id);
        return b.width>0&&b.height>0&&focusable(w);
    }
    bool interactive(NodeId id){
        auto it=widget_at(id);
        return it!=widgets.end()&&it->id==id&&interactive(*it);
    }
    auto placeholder_at(NodeId id){
        return std::lower_bound(placeholders.begin(),placeholders.end(),id,
            [](const Placeholder& hint,NodeId key){return hint.id<key;});
    }
    void erase_placeholder(NodeId id){
        if(placeholders.empty())return;
        auto it=placeholder_at(id);
        if(it==placeholders.end()||it->id!=id)return;
        placeholders.erase(it);
        if(placeholders.empty())std::vector<Placeholder>().swap(placeholders);
    }
    bool configure_placeholder(NodeId id,std::string text){
        get(id);
        const auto w=widget_at(id);
        if(w==widgets.end()||w->id!=id||w->spec.kind!=WidgetKind::TextField)
            throw std::runtime_error("UI placeholder requires a text field.");
        if(text.size()>256||!detail::single_line_utf8(text))
            throw std::runtime_error("UI placeholder requires single-line UTF-8 up to 256 bytes.");
        auto it=placeholder_at(id);
        const bool existing=it!=placeholders.end()&&it->id==id;
        if(existing&&it->text==text)return false;
        if(text.empty()){
            if(!existing)return false;
            erase_placeholder(id);
        }else if(existing)it->text=std::move(text);
        else placeholders.insert(it,{id,std::move(text)});
        if(w->spec.label.empty())invalidate(id);
        return true;
    }
    auto image_at(NodeId id){
        return std::lower_bound(images.begin(),images.end(),id,
            [](const ImageState& image,NodeId key){return image.id<key;});
    }
    void erase_image(NodeId id){
        if(images.empty())return;
        auto it=image_at(id);
        if(it==images.end()||it->id!=id)return;
        images.erase(it);
        if(images.empty()){
            std::vector<ImageState>().swap(images);
            std::vector<UiImagePaint>().swap(image_paint);
        }
    }
    bool configure_image(NodeId id,Handle source,UiImageRegion region,UiImageFit fit,std::uint8_t opacity){
        get(id);const auto w=widget_at(id);
        if(w==widgets.end()||w->id!=id||w->spec.kind!=WidgetKind::Image)
            throw std::runtime_error("UI image requires an image widget.");
        if(fit>UiImageFit::StretchSmooth)throw std::runtime_error("Invalid UI image fit.");
        auto it=image_at(id);
        const bool exists=it!=images.end()&&it->id==id;
        if(!source){if(!exists)return false;erase_image(id);invalidate(id);return true;}
        const auto revision=graphics::validate_ui_image_source(source,region);
        if(exists&&it->source==source&&it->fit==fit&&it->opacity==opacity&&it->region==region)return false;
        const ImageState value{id,source,fit,opacity,revision,region};
        if(exists)*it=value;else images.insert(it,value);
        invalidate(id);return true;
    }
    void refresh_images(){
        if(images.empty())return;
        image_paint.clear();
        for(std::size_t i=0;i<images.size();++i){
            const auto& image=images[i];
            const auto clip=visible_bounds(image.id);
            if(!clip.width||!clip.height)continue;
            image_paint.push_back({0,image.source,image.fit,image.opacity,static_cast<std::uint32_t>(i),0,image.region});
        }
        if(image_paint.empty())return;
        graphics::query_ui_image_revisions(image_paint);
        for(const auto& sample:image_paint){
            const auto& image=images[sample.tag];
            if(sample.revision!=image.revision)invalidate(image.id);
        }
    }
    auto radio_at(NodeId parent){
        return std::lower_bound(radio_selections.begin(),radio_selections.end(),parent,
            [](const RadioSelection& group,NodeId key){return group.parent<key;});
    }
    void prepare_radio(NodeId id){
        const auto parent=nodes[id].parent_index();
        auto it=radio_at(parent);
        if((it==radio_selections.end()||it->parent!=parent)&&radio_selections.size()==radio_selections.capacity())
            radio_selections.reserve(std::min(max_nodes,std::max<std::size_t>(1,radio_selections.capacity()*2)));
    }
    void remove_radio(NodeId id){
        auto it=radio_at(nodes[id].parent_index());
        if(it!=radio_selections.end()&&it->parent==nodes[id].parent_index()&&it->selected==id)
            radio_selections.erase(it);
    }
    // The caller reserves before setting true so updating peer state
    // cannot allocate halfway through an exclusive selection change.
    bool select_radio(NodeId id,bool value){
        auto& w=require_widget(id);
        const bool changed=w.spec.checked!=value;
        const auto parent=nodes[id].parent_index();
        if(value){
            auto group=radio_at(parent);
            if(group==radio_selections.end()||group->parent!=parent)
                radio_selections.insert(group,{parent,id});
            else if(group->selected!=id){
                auto& old=require_widget(group->selected);
                old.spec.checked=false;invalidate(old.id);group->selected=id;
            }
        }else remove_radio(id);
        if(changed){w.spec.checked=value;invalidate(id);}
        return changed;
    }
    void configure(NodeId id,WidgetSpec spec) {
        auto& n=get(id);
        if(spec.label.size()>256)throw std::runtime_error("UI widget text exceeds 256 bytes.");
        if(spec.kind!=WidgetKind::Panel&&spec.kind!=WidgetKind::Label&&spec.kind!=WidgetKind::Paragraph&&spec.kind!=WidgetKind::WrappedParagraph&&
           spec.kind!=WidgetKind::Button&&!toggle_kind(spec.kind)&&spec.kind!=WidgetKind::TextField&&!number_kind(spec.kind)&&spec.kind!=WidgetKind::Image&&!exclusive_kind(spec.kind))
            throw std::runtime_error("Invalid UI widget type.");
        if(spec.kind!=WidgetKind::Panel&&n.spec.direction!=Direction::Leaf)
            throw std::runtime_error("Only panels can be container widgets.");
        if(!toggle_kind(spec.kind)&&!exclusive_kind(spec.kind)&&spec.checked)
            throw std::runtime_error("Only checkboxes, radio buttons, tabs and disclosures have checked state.");
        if(spec.text_align>UiTextAlign::Right||
           (spec.kind==WidgetKind::TextField&&spec.text_align!=UiTextAlign::Left))
            throw std::runtime_error("Invalid UI text alignment (text fields are left-aligned).");
        if(spec.kind==WidgetKind::Image&&(!spec.label.empty()||spec.text_align!=UiTextAlign::Left))
            throw std::runtime_error("UI image widgets require an empty label and default alignment.");
        if(spec.kind==WidgetKind::TextField&&!detail::single_line_utf8(spec.label))
            throw std::runtime_error("UI text field requires valid single-line UTF-8.");
        if((spec.kind==WidgetKind::Paragraph||spec.kind==WidgetKind::WrappedParagraph)&&!detail::paragraph_utf8(spec.label))
            throw std::runtime_error("UI paragraph requires UTF-8, up to 64 LF/CRLF lines and 256 bytes.");
        const auto end=static_cast<std::uint16_t>(spec.kind==WidgetKind::TextField?spec.label.size():0);
        const bool ascii=spec.kind!=WidgetKind::TextField||ascii_only(spec.label);
        const bool new_radio=exclusive_kind(spec.kind), new_checked=spec.checked;
        if(new_radio&&new_checked)prepare_radio(id);
        auto it=widget_at(id);
        const bool was_radio=it!=widgets.end()&&it->id==id&&exclusive_kind(it->spec.kind);
        if(it==widgets.end()||it->id!=id){widgets.insert(it,Widget{id,std::move(spec),end,ascii});invalidate(id);}
        else if(it->spec!=spec){
            if(drag==id)drag=no_node;
            if(it->spec.kind==WidgetKind::TextField&&spec.kind!=WidgetKind::TextField)
                erase_placeholder(id);
            if(it->spec.kind==WidgetKind::Image&&spec.kind!=WidgetKind::Image)
                erase_image(id);
            if(it->spec.kind!=spec.kind||(spec.kind==WidgetKind::TextField&&it->spec.label!=spec.label)){
                it->cursor=end;it->ascii=ascii;it->trailing=false;it->anchor=no_anchor;
            }
            it->spec=std::move(spec);invalidate(id);
        }
        if(new_radio&&!was_radio)++radio_count;else if(!new_radio&&was_radio)--radio_count;
        if(new_radio)select_radio(id,new_checked);else if(was_radio)remove_radio(id);
        if(focus==id&&!interactive(id)){focus=no_node;invalidate(id);}
        if(hover==id&&!interactive(id)){hover=no_node;invalidate(id);}
    }
    Widget& require_widget(NodeId id){
        const auto it=widget_at(id);
        if(it==widgets.end()||it->id!=id)throw std::runtime_error("UI node has no widget.");
        return *it;
    }
    bool set_enabled(NodeId id,bool value){return set_enabled(require_widget(id),value);}
    bool set_enabled(Widget& w,bool value){
        const auto id=w.id;
        if(w.spec.enabled==value)return false;
        w.spec.enabled=value;
        if(!value){
            if(drag==id)drag=no_node;
            if(focus==id)focus=no_node;
            if(hover==id)hover=no_node;
        }
        invalidate(id);return true;
    }
    static void validate_label(const Widget& w,std::string_view text){
        if(w.spec.kind==WidgetKind::TextField||w.spec.kind==WidgetKind::Image)
            throw std::runtime_error("UI display label requires a non-field, non-image widget.");
        if(text.size()>256)throw std::runtime_error("UI widget text exceeds 256 bytes.");
        if((w.spec.kind==WidgetKind::Paragraph||w.spec.kind==WidgetKind::WrappedParagraph)&&!detail::paragraph_utf8(text))
            throw std::runtime_error("UI paragraph requires UTF-8, up to 64 LF/CRLF lines and 256 bytes.");
    }
    bool set_label(Widget& w,std::string&& text){
        if(w.spec.label==text)return false;
        w.spec.label=std::move(text);invalidate(w.id);return true;
    }
    template<typename Updates,typename Validate>
    void batch_widgets(const Updates& updates,std::array<std::uint16_t,max_nodes>& indexes,Validate validate){
        auto previous=widgets.end();
        for(std::size_t i=0;i<updates.size();++i){
            const auto& u=updates[i];auto pos=widgets.end();
            if(previous!=widgets.end()){
                if(previous->id==u.node)pos=previous;
                else if(previous->id<u.node){auto next=previous+1;if(next!=widgets.end()&&next->id==u.node)pos=next;}
            }
            if(pos==widgets.end())pos=widget_at(u.node);
            if(pos==widgets.end()||pos->id!=u.node)throw std::runtime_error("UI node has no widget.");
            validate(*pos,u);indexes[i]=static_cast<std::uint16_t>(pos-widgets.begin());previous=pos;
        }
    }
    bool set_checked(NodeId id,bool value){
        auto& w=require_widget(id);
        if(exclusive_kind(w.spec.kind)){
            if(value)prepare_radio(id);
            return select_radio(id,value);
        }
        if(!toggle_kind(w.spec.kind))
            throw std::runtime_error("UI checked state requires a checkbox, switch, radio button, tab or disclosure.");
        if(w.spec.checked==value)return false;
        w.spec.checked=value;invalidate(id);return true;
    }
    static void validate_value(const Widget& w,std::string_view value){
        if(w.spec.kind!=WidgetKind::TextField)
            throw std::runtime_error("UI value requires a text field.");
        if(value.size()>256||!detail::single_line_utf8(value))
            throw std::runtime_error("UI text field requires single-line UTF-8 up to 256 bytes.");
    }
    bool finish_value(Widget& w){
        w.cursor=static_cast<std::uint16_t>(w.spec.label.size());
        w.ascii=ascii_only(w.spec.label);w.trailing=false;
        w.anchor=no_anchor;w.anchor_trailing=false;
        if(drag==w.id)drag=no_node;
        invalidate(w.id);return true;
    }
    bool set_value(NodeId id,std::string_view value){
        auto& w=require_widget(id);validate_value(w,value);
        if(w.spec.label==value)return false;
        w.spec.label.assign(value);return finish_value(w);
    }
    bool set_value(Widget& w,std::string&& value){
        if(w.spec.label==value)return false;
        w.spec.label=std::move(value);return finish_value(w);
    }
    bool set_selection(NodeId id,std::size_t anchor,std::size_t caret){
        auto& w=require_widget(id);
        if(w.spec.kind!=WidgetKind::TextField)
            throw std::runtime_error("UI selection requires a text field.");
        const auto& text=w.spec.label;
        const auto valid=[&](std::size_t p){
            return p<=text.size()&&(w.ascii||grapheme::at_or_after(text,p)==p);
        };
        if(!valid(anchor)||!valid(caret))
            throw std::runtime_error("UI selection offsets must be UTF-8 grapheme boundaries within the field.");
        const auto next_anchor=anchor==caret?no_anchor:static_cast<std::uint16_t>(anchor);
        if(w.cursor==caret&&w.anchor==next_anchor&&!w.trailing&&!w.anchor_trailing)return false;
        w.cursor=static_cast<std::uint16_t>(caret);w.anchor=next_anchor;
        w.trailing=false;w.anchor_trailing=false;
        if(drag==id)drag=no_node;
        invalidate(id);return true;
    }
    NodeId focused(){
        require_layout();
        return interactive(focus)?focus:no_node;
    }
    bool set_focus(NodeId id,bool reveal_target){
        require_layout();
        const auto old=focus;
        bool moved=false;
        if(id!=no_node){
            get(id);
            auto it=widget_at(id);
            if(it==widgets.end()||it->id!=id||!focusable(*it))return false;
            if(reveal_target&&!scroll_states.empty()&&
               (visible_bounds(id)!=nodes[id].bounds||!interactive(*it))){
                // Read-only preflight: impossible targets cannot change
                // any scroll offset, capture or the current focus.
                const auto plan=calculate_reveal(id,false);
                if(!plan.possible)return false;
                if(plan.changed){
                    calculate_reveal(id,true);
                    dirty=true;layout(width,height);moved=true;
                }
            }
            if(!interactive(id))return false;
        }
        if(old==id&&!moved)return false;
        drag=scroll_drag=no_node;
        focus=id;invalidate_transition(old,focus);
        return true;
    }
    NodeId cycle_ordered_focus(int direction,bool& moved_viewport){
        const auto count=tab_order_ids.size();
        if(!count)return no_node;
        std::size_t start;
        if(tab_cursor<count&&tab_order_ids[tab_cursor]==focus)start=tab_cursor;
        else{
            const auto it=std::find(tab_order_ids.begin(),tab_order_ids.end(),focus);
            start=it!=tab_order_ids.end()?static_cast<std::size_t>(it-tab_order_ids.begin()):(direction>0?count-1:0);
        }
        for(std::size_t n=1;n<=count;++n){
            const auto i=direction>0?(start+n)%count:(start+count-(n%count))%count;
            const auto id=tab_order_ids[i];const auto w=widget_at(id);
            if(w==widgets.end()||w->id!=id)continue;
            if(!focus_reveal_enabled||scroll_states.empty()){
                if(interactive(*w)){tab_cursor=i;return id;}
                continue;
            }
            if(!focusable(*w)||nodes[id].reveal_blocked())continue;
            if(visible_bounds(id)==nodes[id].bounds&&interactive(*w)){tab_cursor=i;return id;}
            const auto plan=calculate_reveal(id,false);
            if(!plan.possible)continue;
            if(plan.changed){
                calculate_reveal(id,true);dirty=true;layout(width,height);moved_viewport=true;tab_cursor=i;
                return interactive(*w)?id:no_node;
            }
            if(interactive(*w)){tab_cursor=i;return id;}
        }
        return no_node;
    }
    NodeId cycle_focus(int direction,bool& moved_viewport){
        if(!tab_order_ids.empty())return cycle_ordered_focus(direction,moved_viewport);
        if(widgets.empty())return no_node;
        const auto it=widget_at(focus);
        const auto count=widgets.size();
        std::size_t start=it!=widgets.end()&&it->id==focus?
            static_cast<std::size_t>(it-widgets.begin()):(direction>0?count-1:0);
        for(std::size_t n=1;n<=count;++n){
            const auto i=direction>0?(start+n)%count:(start+count-(n%count))%count;
            const auto& w=widgets[i];
            if(!focus_reveal_enabled||scroll_states.empty()){
                if(interactive(w))return w.id;
                continue;
            }
            if(!focusable(w)||nodes[w.id].reveal_blocked())continue;
            if(visible_bounds(w.id)==nodes[w.id].bounds&&interactive(w))return w.id;
            // Feasibility walk is read-only on impossible candidates; only
            // the chosen focus target may cause a layout.
            const auto plan=calculate_reveal(w.id,false);
            if(!plan.possible)continue;
            if(plan.changed){
                calculate_reveal(w.id,true);
                dirty=true;layout(width,height);moved_viewport=true;
                return interactive(w)?w.id:no_node;
            }
            if(interactive(w))return w.id;
        }
        return no_node;
    }
    int place_caret(NodeId id,int press_x,bool was_focused,bool extend=false,int display_scroll=-1){
        if(!pointer_caret_enabled||id==no_node)return -1;
        auto it=widget_at(id);
        if(it==widgets.end()||it->id!=id||it->spec.kind!=WidgetKind::TextField)return -1;
        auto& w=*it;const auto b=nodes[id].bounds;
        const auto& text=w.spec.label;
        const int origin=b.x+std::min(8,b.width);
        const auto clamp=[](std::int64_t x){
            return static_cast<int>(std::clamp<std::int64_t>(x,std::numeric_limits<int>::min(),std::numeric_limits<int>::max()));
        };
        const int click_x=clamp(static_cast<std::int64_t>(press_x)-origin);
        font::CaretPosition current{w.cursor,0,w.trailing},chosen{};
        int position=click_x;
        if(font_id){
            current=font::visual_caret(font_id,text,w.cursor,w.trailing);
            if(display_scroll<0)display_scroll=was_focused?std::max(0,current.x-std::max(0,b.width-10)):0;
            position=clamp(static_cast<std::int64_t>(click_x)+display_scroll);
            chosen=font::hit_visual(font_id,text,position);
        }else{
            const int cell=6*colors.scale;
            int cursor_col=w.ascii?w.cursor:0;
            if(!w.ascii)for(std::size_t p=0;p<w.cursor;p+=detail::utf8_width(text,p))++cursor_col;
            current.x=cursor_col*cell;current.trailing=false;
            if(display_scroll<0)display_scroll=was_focused?std::max(0,cursor_col-std::max(0,(b.width-10)/cell))*cell:0;
            position=clamp(static_cast<std::int64_t>(click_x)+display_scroll);
            auto distance=[&](int value){
                const auto delta=static_cast<std::int64_t>(position)-value;return delta<0?-delta:delta;
            };
            chosen={0,0,false};
            if(w.ascii){
                auto index=static_cast<std::size_t>(std::clamp<std::int64_t>(
                    (static_cast<std::int64_t>(position)+cell/2-1)/cell,0,static_cast<std::int64_t>(text.size())));
                chosen={index,static_cast<int>(index)*cell,false};
            }else{
                const auto boundaries=grapheme::boundaries(text);
                std::size_t next_boundary=1;int column=0;
                for(std::size_t p=0;p<text.size();){
                    p+=detail::utf8_width(text,p);++column;
                    if(next_boundary<boundaries.size()&&boundaries[next_boundary]==p){
                        const int x=column*cell;
                        if(distance(x)<distance(chosen.x))chosen={p,x,false};
                        ++next_boundary;
                    }
                }
            }
        }
        // At coincident bidi stops, a click at the same visible x keeps
        // the focused field's existing affinity instead of jumping.
        if(was_focused&&chosen.x==current.x)chosen=current;
        const bool moved=w.cursor!=chosen.byte||w.trailing!=chosen.trailing;
        if(extend){
            if(moved&&w.anchor==no_anchor){w.anchor=w.cursor;w.anchor_trailing=w.trailing;}
        }else if(w.anchor!=no_anchor){w.anchor=no_anchor;invalidate(id);}
        if(moved){w.cursor=static_cast<std::uint16_t>(chosen.byte);w.trailing=chosen.trailing;invalidate(id);}
        return display_scroll;
    }
    bool set_range(Widget& w,int value){
        if(w.cursor==value)return false;
        w.cursor=static_cast<std::uint16_t>(value);invalidate(w.id);return true;
    }
    bool pointer_range(Widget& w,int x){
        const auto b=nodes[w.id].bounds;
        const auto track=ui_range_track(b.x,b.width);
        const int span=track.width-1;
        if(span<=0)return false;
        const auto offset=std::clamp<std::int64_t>(static_cast<std::int64_t>(x)-track.x,0,span);
        return set_range(w,static_cast<int>((offset*ui_range_max+span/2)/span));
    }
    bool pointer_spin(Widget& w,int x){
        const auto b=nodes[w.id].bounds;
        const int side=ui_spin_button_width(b.width,b.height);
        if(!side)return false;
        if(x>=b.x&&x<b.x+side)return set_range(w,std::max(0,int(w.cursor)-1));
        if(x>=b.x+b.width-side&&x<b.x+b.width)return set_range(w,std::min(ui_range_max,int(w.cursor)+1));
        return false;
    }
    std::optional<ValueChange> drag_to(int x,bool release){
        if(drag==no_node)return std::nullopt;
        if(drag!=focus||!interactive(drag)){drag=no_node;return std::nullopt;}
        std::optional<ValueChange> result;
        auto& w=*widget_at(drag);
        // Repeated coordinates, including a release after the final motion,
        // must not advance selection as the caret scrolls.
        if(x!=drag_x){
            drag_x=x;
            if(w.spec.kind==WidgetKind::Slider){
                if(pointer_range(w,x))result=ValueChange{w.id,w.cursor};
            }else{
            const auto b=nodes[drag].bounds;
            // Outside the horizontal field edges select to the visual line
            // edge. Inside, map against the last displayed scroll position.
            const int px=x<b.x?std::numeric_limits<int>::min():
                x>=b.x+b.width?std::numeric_limits<int>::max():x;
            place_caret(drag,px,true,true,drag_scroll);
            }
        }
        if(release)drag=no_node;
        return result;
    }
    Activation activate_control(NodeId id){
        if(id==no_node)return {no_node,false};
        auto& spec=widget_at(id)->spec;
        if(spec.kind==WidgetKind::TextField||keyboard_number_kind(spec.kind))return {no_node,false};
        if(toggle_kind(spec.kind)){
            spec.checked=!spec.checked;invalidate(id);
            return {id,spec.checked};
        }
        if(exclusive_kind(spec.kind)){
            set_checked(id,true);return {id,true};
        }
        return {id,false};
    }
    Event dispatch(PointerInput input,int tab,bool activate){
        require_layout();
        if(tab<-1||tab>1)throw std::runtime_error("UI tab direction requires -1, 0 or 1.");
        refresh_images();
        drag=scroll_drag=no_node; // legacy pointer snapshot has no ordered capture
        const auto old_focus=focus,old_hover=hover;
        auto target=hit(input.x,input.y);
        hover=interactive(target)?target:no_node;
        if(!interactive(focus))focus=no_node;
        NodeId activated=no_node;
        if(input.pressed){
            bool moved=false;
            if(bar_press(input.press_x,input.press_y,false,moved)){
                if(moved){target=hit(input.x,input.y);hover=interactive(target)?target:no_node;}
            }else{
                target=hit(input.press_x,input.press_y);
                focus=interactive(target)?target:no_node;
                if(focus!=no_node&&widget_at(focus)->spec.kind==WidgetKind::Slider)
                    pointer_range(*widget_at(focus),input.press_x);
                else if(focus!=no_node&&widget_at(focus)->spec.kind==WidgetKind::SpinBox)
                    pointer_spin(*widget_at(focus),input.press_x);
                else place_caret(focus,input.press_x,focus==old_focus);
                activated=focus;
            }
        }else{
            if(tab){
                bool moved=false;focus=cycle_focus(tab,moved);
                if(moved){target=hit(input.x,input.y);hover=interactive(target)?target:no_node;}
            }
            if(activate)activated=focus;
        }
        const auto activation=activate_control(activated);
        invalidate_transition(old_focus,focus);invalidate_transition(old_hover,hover);
        return {activation.id,focus,hover,activation.checked,redraw};
    }
    bool edit(std::span<const TextEdit> events){
        require_layout();
        if(events.size()>max_text_events)throw std::runtime_error("Too many UI text events.");
        for(const auto& e:events){
            if(e.action<EditAction::Insert||e.action>EditAction::SelectAll||
               e.text.size()>256||(e.action==EditAction::Insert?!detail::single_line_utf8(e.text):!e.text.empty()))
                throw std::runtime_error("Invalid UI text event.");
        }
        if(!events.empty())drag=scroll_drag=no_node; // keyboard edits terminate capture
        if(!interactive(focus))return false;
        auto& w=*widget_at(focus);
        if(keyboard_number_kind(w.spec.kind)){
            bool changed=false;const int step=number_step(w.spec.kind);
            for(const auto& e:events){
                int value=w.cursor;
                switch(e.action){
                    case EditAction::Left:case EditAction::VisualLeft:value-=step;break;
                    case EditAction::Right:case EditAction::VisualRight:value+=step;break;
                    case EditAction::SelectLeft:case EditAction::SelectVisualLeft:value-=step*10;break;
                    case EditAction::SelectRight:case EditAction::SelectVisualRight:value+=step*10;break;
                    case EditAction::Home:case EditAction::SelectHome:value=0;break;
                    case EditAction::End:case EditAction::SelectEnd:value=ui_range_max;break;
                    default:break;
                }
                changed=set_range(w,std::clamp(value,0,ui_range_max))||changed;
            }
            return changed;
        }
        if(w.spec.kind!=WidgetKind::TextField)return false;
        auto& s=w.spec.label;std::size_t cursor=w.cursor;bool changed=false;
        auto left=[&]{return w.ascii?(cursor?cursor-1:0):grapheme::previous(s,cursor);};
        auto right=[&]{return w.ascii?std::min(s.size(),cursor+1):grapheme::next(s,cursor);};
        auto normalize_after_delete=[&]{
            if(!w.ascii){w.ascii=ascii_only(s);if(!w.ascii)cursor=grapheme::at_or_after(s,cursor);}
        };
        auto clear=[&]{w.anchor=no_anchor;};
        auto extend=[&]{
            if(w.anchor==no_anchor){w.anchor=static_cast<std::uint16_t>(cursor);w.anchor_trailing=w.trailing;}
        };
        auto visual=[&](int direction){
            if(font_id){
                auto p=font::move_visual(font_id,s,cursor,w.trailing,direction);
                cursor=p.byte;w.trailing=p.trailing;
            }else{cursor=direction<0?left():right();w.trailing=false;}
        };
        for(const auto& e:events){
            const auto previous=cursor;const bool previous_trailing=w.trailing;
            const auto previous_anchor=w.anchor;
            w.cursor=static_cast<std::uint16_t>(cursor);
            const auto range=w.range();
            const bool selected=range.begin!=range.end;
            auto erase_selection=[&]{
                s.erase(range.begin,range.end-range.begin);cursor=range.begin;
                normalize_after_delete();w.trailing=false;clear();changed=true;
            };
            switch(e.action){
                case EditAction::Insert:
                    if(!e.text.empty()&&e.text.size()<=256-(s.size()-(range.end-range.begin))){
                        s.replace(range.begin,range.end-range.begin,e.text);cursor=range.begin+e.text.size();
                        w.ascii=selected?ascii_only(s):w.ascii&&ascii_only(e.text);
                        if(!w.ascii)cursor=grapheme::at_or_after(s,cursor);
                        w.trailing=false;clear();changed=true;
                    }break;
                case EditAction::Backspace:
                    if(selected)erase_selection();
                    else if(cursor){cursor=left();s.erase(cursor,previous-cursor);normalize_after_delete();w.trailing=false;clear();changed=true;}
                    break;
                case EditAction::Delete:
                    if(selected)erase_selection();
                    else if(cursor<s.size()){s.erase(cursor,right()-cursor);normalize_after_delete();w.trailing=false;clear();changed=true;}
                    break;
                case EditAction::Left:cursor=selected?range.begin:left();w.trailing=false;clear();break;
                case EditAction::Right:cursor=selected?range.end:right();w.trailing=false;clear();break;
                case EditAction::Home:cursor=0;w.trailing=false;clear();break;
                case EditAction::End:cursor=s.size();w.trailing=false;clear();break;
                case EditAction::VisualLeft:case EditAction::VisualRight:{
                    const int direction=e.action==EditAction::VisualLeft?-1:1;
                    if(selected){
                        if(font_id){
                            auto a=font::visual_caret(font_id,s,w.anchor,w.anchor_trailing);
                            auto b=font::visual_caret(font_id,s,cursor,w.trailing);
                            if(direction<0?a.x<b.x:a.x>b.x){cursor=a.byte;w.trailing=a.trailing;}
                        }else{cursor=direction<0?range.begin:range.end;w.trailing=false;}
                    }else visual(direction);
                    clear();break;
                }
                case EditAction::SelectLeft:extend();cursor=left();w.trailing=false;break;
                case EditAction::SelectRight:extend();cursor=right();w.trailing=false;break;
                case EditAction::SelectVisualLeft:extend();visual(-1);break;
                case EditAction::SelectVisualRight:extend();visual(1);break;
                case EditAction::SelectHome:extend();cursor=0;w.trailing=false;break;
                case EditAction::SelectEnd:extend();cursor=s.size();w.trailing=false;break;
                case EditAction::SelectAll:w.anchor=0;w.anchor_trailing=false;cursor=s.size();w.trailing=false;break;
            }
            changed=changed||cursor!=previous||w.trailing!=previous_trailing||w.anchor!=previous_anchor;
        }
        w.cursor=static_cast<std::uint16_t>(cursor);
        if(changed)invalidate(focus);
        return changed;
    }
    void clipboard_edit(Handle window,UiAction action){
        if(!interactive(focus))return;
        auto& w=*widget_at(focus);
        if(w.spec.kind!=WidgetKind::TextField)return;
        if(action==UiAction::Paste){
            if(auto value=graphics::ui_clipboard_read(window)){
                const TextEdit insertion{EditAction::Insert,std::move(*value)};
                edit(std::span<const TextEdit>(&insertion,1));
            }
        }else{
            const auto range=w.range();
            if(range.begin==range.end)return;
            const auto text=std::string_view(w.spec.label).substr(range.begin,range.end-range.begin);
            if(graphics::ui_clipboard_write(window,text)&&action==UiAction::Cut){
                const TextEdit deletion{EditAction::Delete,{}};
                edit(std::span<const TextEdit>(&deletion,1));
            }
        }
    }
    // Visible sibling rectangles are disjoint; only the deepest hit and
    // its ancestors can contain a point. For wide scroll-heavy layouts,
    // reuse the indexed hit path instead of scanning every sibling's state.
    // Small/narrow layouts keep the old fast linear path. Bound ancestor
    // work so a deep path falls back to a disjoint reverse-scan prefix.
    template<class Visit> bool visit_scroll_at(int x,int y,Visit visit){
        auto end=scroll_states.end();
        if(scroll_states.size()>=64&&!hit_groups.empty()){
            const auto target=hit(x,y);
            if(target==no_node)return false;
            auto id=static_cast<std::uint16_t>(target);
            for(unsigned depth=0;id!=no_parent&&depth<32;++depth){
                if(auto* s=scroll_state(id);s&&visit(*s))return true;
                id=nodes[id].parent_index();
            }
            if(id==no_parent)return false;
            // Unvisited ancestors have IDs <= the next ancestor. No
            // already-visited descendant can be visited a second time.
            end=std::upper_bound(scroll_states.begin(),end,id,
                [](NodeId key,const ScrollState& s){return key<s.id;});
        }
        while(end!=scroll_states.begin()){
            auto& s=*--end;
            if(contains(visible_bounds(s.id),x,y)&&visit(s))return true;
        }
        return false;
    }
    // Track press precedes the ordinary widget hit test. Ancestor clips
    // prevent a nested bar from being clickable outside its viewport.
    bool bar_press(int x,int y,bool ordered,bool& moved){
        scroll_drag=no_node;
        if(!bar_count)return false;
        return visit_scroll_at(x,y,[&](ScrollState& state){
            if(!state.scrollbar)return false;
            const auto bar=bar_geometry(state);
            if(!contains(bar.track,x,y))return false;
            if(contains(bar.thumb,x,y)){
                if(ordered&&bar.track.height>bar.thumb.height){
                    scroll_drag=state.id;scroll_grab=y-bar.thumb.y;scroll_drag_y=y;
                }
            }else{
                const int page=y<bar.thumb.y?-bar.track.height:bar.track.height;
                const int next=static_cast<int>(std::clamp<std::int64_t>(
                    static_cast<std::int64_t>(state.offset)+page,0,state.maximum));
                if(next!=state.offset){
                    const int displacement=next-state.offset;state.offset=next;
                    relayout_scroll(visible_bounds(state.id),state.id,displacement);moved=true;
                }
            }
            return true;
        });
    }
    bool bar_drag_to(int y,bool release){
        if(scroll_drag==no_node)return false;
        const auto id=scroll_drag;
        auto* s=scroll_state(id);
        if(!s||!s->scrollbar){scroll_drag=no_node;return false;}
        const auto bar=bar_geometry(*s);
        const int travel=bar.track.height-bar.thumb.height;
        if(travel<=0){scroll_drag=no_node;return false;}
        bool moved=false;
        // A press and release at the same pixel must not quantize the
        // existing offset to the nearest thumb position.
        if(y!=scroll_drag_y){
            scroll_drag_y=y;
            const auto pixel=std::clamp<std::int64_t>(
                static_cast<std::int64_t>(y)-scroll_grab-bar.track.y,0,travel);
            const int next=static_cast<int>((pixel*s->maximum+travel/2)/travel);
            if(next!=s->offset){
                const int displacement=next-s->offset;s->offset=next;
                relayout_scroll(visible_bounds(id),id,displacement);moved=true;
                // Only a relayout caused by this captured gesture preserves
                // capture; external layout and other input cancel it.
                if(!release)scroll_drag=id;
            }
        }
        if(release)scroll_drag=no_node;
        return moved;
    }
    bool wheel_scroll(int x,int y,int delta){
        // A point can be inside only one sibling path. Descendants have
        // larger IDs, so reverse scroll-state order visits the innermost
        // visible viewport first. Pass any unused pixels to its ancestors.
        int remaining=delta;
        if(!remaining)return false;
        Rect affected{};NodeId only=no_node;int displacement=0,changed=0;
        visit_scroll_at(x,y,[&](ScrollState& s){
            const int next=static_cast<int>(std::clamp<std::int64_t>(
                static_cast<std::int64_t>(s.offset)+remaining,0,s.maximum));
            if(next!=s.offset){
                affected=unite(affected,visible_bounds(s.id));
                only=s.id;displacement=next-s.offset;++changed;
            }
            remaining-=next-s.offset;s.offset=next;return !remaining;
        });
        if(!changed)return false;
        // Multiple changed nested viewports retain the general layout path.
        relayout_scroll(affected,changed==1?only:no_node,displacement);return true;
    }
    static int radio_direction(UiAction action){
        switch(action){
            case UiAction::Left:case UiAction::VisualLeft:case UiAction::RangeDecrease:return -1;
            case UiAction::Right:case UiAction::VisualRight:case UiAction::RangeIncrease:return 1;
            case UiAction::Home:case UiAction::RangeMinimum:return -2;
            case UiAction::End:case UiAction::RangeMaximum:return 2;
            default:return 0;
        }
    }
    NodeId navigate_radio(int direction,bool& moved_viewport){
        const auto original=focus;const auto parent=nodes[original].parent_index();
        if(parent==no_parent)return no_node;
        NodeId first=no_node,last=no_node,previous=no_node,next=no_node;bool passed=false;
        for(auto id=nodes[parent].first;id!=no_node;id=nodes[id].next){
            if(id==original){
                passed=true;
                if(direction==-2&&first==no_node)return no_node;
                if(direction==-1&&previous!=no_node)break;
                continue;
            }
            if(!passed&&(direction==2||(direction==1&&first!=no_node)))continue;
            if(passed&&direction==-2)break;
            auto w=widget_at(id);if(w==widgets.end()||w->id!=id||!exclusive_kind(w->spec.kind)||!focusable(*w))continue;
            if(!interactive(*w)){
                if(!focus_reveal_enabled||scroll_states.empty()||nodes[id].reveal_blocked()||!calculate_reveal(id,false).possible)
                    continue;
            }
            if(first==no_node)first=id;
            last=id;
            if(!passed)previous=id;else if(next==no_node)next=id;
            if((direction==1&&passed)||(direction==-2&&!passed))break;
        }
        NodeId target=no_node;
        if(direction==-2)target=first;else if(direction==2)target=last;
        else if(direction<0)target=previous==no_node?last:previous;
        else target=next==no_node?first:next;
        if(target==no_node)return no_node;
        // Home/end should not jump away if the focused radio is already
        // the corresponding endpoint among eligible siblings.
        if(direction==-2&&previous==no_node)return no_node;
        if(direction==2&&next==no_node)return no_node;
        prepare_radio(target);
        const auto before=passes;
        if(!set_focus(target,focus_reveal_enabled))return no_node;
        moved_viewport=moved_viewport||passes!=before;
        set_checked(target,true);return target;
    }
    OrderedResult dispatch_events(int x,int y,std::span<const UiInputEvent> events,bool overflow,Handle clipboard_window=0){
        require_layout();
        if(events.size()>max_ui_events)throw std::runtime_error("Too many ordered UI events.");
        // Validate the complete batch before changing any state.
        for(const auto& e:events){
            const bool valid=e.action>=UiAction::Insert&&
                (e.action<=UiAction::PointerCancel||
                 (e.action>=UiAction::Wheel&&e.action<=UiAction::RangeMaximum)||
                 (clipboard_window&&e.action>=UiAction::Copy&&e.action<=UiAction::Paste));
            if(!valid||e.delta < -max_ui_scroll_delta||e.delta>max_ui_scroll_delta||
               (e.action!=UiAction::Wheel&&e.delta!=0)||e.text.size()>256||
               (e.action==UiAction::Insert?!detail::single_line_utf8(e.text):!e.text.empty()))
                throw std::runtime_error("Invalid ordered UI event.");
        }
        refresh_images();
        OrderedResult result;
        result.activations.reserve(std::count_if(events.begin(),events.end(),[](const auto& e){
            return e.action==UiAction::Press||e.action==UiAction::Activate;
        }));
        auto observe=[&](Activation a){
            if(a.id!=no_node)result.activations.push_back(a);
        };
        // One hover hit test per poll, plus one per actual pointer press.
        // Text edits and key activation do not scan the layout tree.
        const auto old_hover=hover,target=hit(x,y);
        hover=interactive(target)?target:no_node;
        invalidate_transition(old_hover,hover);
        if(focus!=no_node&&!interactive(focus)){invalidate(focus);focus=no_node;}
        bool moved_viewport=false;
        for(const auto& e:events){
            const auto old_focus=focus;
            const int radio_step=radio_count?radio_direction(e.action):0;
            if(radio_step&&interactive(focus)&&exclusive_kind(widget_at(focus)->spec.kind)){
                const auto selected=navigate_radio(radio_step,moved_viewport);
                if(selected!=no_node)observe({selected,true});
            }else if(e.action<=UiAction::End||(e.action>=UiAction::VisualLeft&&e.action<=UiAction::SelectAll)){
                const auto action=e.action>=UiAction::VisualLeft?
                    static_cast<EditAction>(static_cast<int>(e.action)-4):static_cast<EditAction>(e.action);
                const TextEdit edit_event{action,e.text};
                if(edit(std::span<const TextEdit>(&edit_event,1))&&focus!=no_node){
                    const auto& w=*widget_at(focus);
                    if(keyboard_number_kind(w.spec.kind))result.changes.push_back({w.id,w.cursor});
                }
            }else if(e.action>=UiAction::RangeDecrease&&e.action<=UiAction::RangeMaximum){
                if(interactive(focus)&&keyboard_number_kind(widget_at(focus)->spec.kind)){
                    drag=scroll_drag=no_node;
                    auto& w=*widget_at(focus);int value=w.cursor;const int step=number_step(w.spec.kind);
                    switch(e.action){
                        case UiAction::RangeDecrease:value-=step;break;
                        case UiAction::RangeIncrease:value+=step;break;
                        case UiAction::RangePageDecrease:value-=step*10;break;
                        case UiAction::RangePageIncrease:value+=step*10;break;
                        case UiAction::RangeMinimum:value=0;break;
                        case UiAction::RangeMaximum:value=ui_range_max;break;
                        default:break;
                    }
                    if(set_range(w,std::clamp(value,0,ui_range_max)))result.changes.push_back({w.id,w.cursor});
                }
            }else if(e.action==UiAction::Press){
                drag=no_node;
                if(!bar_press(e.x,e.y,true,moved_viewport)){
                    const auto pressed=hit(e.x,e.y);
                    focus=interactive(pressed)?pressed:no_node;
                    if(focus!=no_node&&widget_at(focus)->spec.kind==WidgetKind::Slider){
                        auto& w=*widget_at(focus);
                        if(pointer_range(w,e.x))result.changes.push_back({w.id,w.cursor});
                        drag=focus;drag_x=e.x;
                    }else if(focus!=no_node&&widget_at(focus)->spec.kind==WidgetKind::SpinBox){
                        auto& w=*widget_at(focus);
                        if(pointer_spin(w,e.x))result.changes.push_back({w.id,w.cursor});
                    }else{
                        const int scroll=place_caret(focus,e.x,focus==old_focus);
                        if(scroll>=0){drag=focus;drag_x=e.x;drag_scroll=scroll;}
                        observe(activate_control(focus));
                    }
                }
            }else if(e.action==UiAction::PointerMove||e.action==UiAction::PointerRelease){
                if(scroll_drag!=no_node)moved_viewport=bar_drag_to(e.y,e.action==UiAction::PointerRelease)||moved_viewport;
                else if(auto changed=drag_to(e.x,e.action==UiAction::PointerRelease))result.changes.push_back(*changed);
            }else if(e.action==UiAction::Wheel){
                scroll_drag=no_node;
                moved_viewport=wheel_scroll(e.x,e.y,e.delta)||moved_viewport;
            }else if(e.action>=UiAction::Copy&&e.action<=UiAction::Paste){
                drag=scroll_drag=no_node;clipboard_edit(clipboard_window,e.action);
            }else if(e.action==UiAction::PointerCancel){
                drag=scroll_drag=no_node;
            }else if(e.action==UiAction::TabForward||e.action==UiAction::TabBackward){
                drag=scroll_drag=no_node;focus=cycle_focus(e.action==UiAction::TabForward?1:-1,moved_viewport);
            }else{
                drag=scroll_drag=no_node;observe(activate_control(focus));
            }
            invalidate_transition(old_focus,focus);
        }
        if(moved_viewport){
            // Layout clears hover and pointer capture; restore hover using
            // the final sampled pointer against the new geometry.
            const auto old=hover,target_after=hit(x,y);
            hover=interactive(target_after)?target_after:no_node;invalidate_transition(old,hover);
        }
        if(overflow)drag=scroll_drag=no_node; // a lost release must not leave a stale gesture
        result.focus=focus;result.hover=hover;result.redraw=redraw;
        return result;
    }
    bool set_style(NodeId id,WidgetStyle value){
        require_widget(id);
        if(value.mask>63||value.corner_radius>64||value.border_width>64)throw std::runtime_error("Invalid UI style mask, radius or border width.");
        if(!value.border_width)value.border={0,0,0,255};else value.border.a=255;
        for(std::size_t i=0;i<value.colors.size();++i){
            if(!(value.mask&(1u<<i)))value.colors[i]={0,0,0,255};
            else value.colors[i].a=255;
        }
        auto it=std::lower_bound(styles.begin(),styles.end(),id,
            [](const StyledWidget& item,NodeId n){return item.id<n;});
        if(it!=styles.end()&&it->id==id){
            if(!value.mask&&!value.corner_radius&&!value.border_width){
                styles.erase(it);
                if(styles.empty())std::vector<StyledWidget>().swap(styles);
            }else{
                if(it->value==value)return false;
                it->value=value;
            }
        }else{
            if(!value.mask&&!value.corner_radius&&!value.border_width)return false;
            styles.insert(it,{id,value});
        }
        if(rounded_paint.capacity()&&std::none_of(styles.begin(),styles.end(),[](const StyledWidget& item){return item.value.corner_radius!=0||item.value.border_width!=0;}))
            std::vector<UiRoundedPaint>().swap(rounded_paint);
        invalidate(id);return true;
    }
    bool set_corner_radius(NodeId id,std::uint8_t radius){
        require_widget(id);
        auto it=std::lower_bound(styles.begin(),styles.end(),id,[](const StyledWidget& item,NodeId n){return item.id<n;});
        auto value=it!=styles.end()&&it->id==id?it->value:WidgetStyle{};
        value.corner_radius=radius;return set_style(id,value);
    }
    bool set_border(NodeId id,std::uint8_t width,Color color){
        require_widget(id);
        auto it=std::lower_bound(styles.begin(),styles.end(),id,[](const StyledWidget& item,NodeId n){return item.id<n;});
        auto value=it!=styles.end()&&it->id==id?it->value:WidgetStyle{};
        value.border_width=width;value.border=color;return set_style(id,value);
    }
    bool render(Handle canvas,bool force){
        require_layout();
        if(font_id)font::validate(font_id);
        refresh_images();
        const bool same_canvas=last_canvas==canvas;
        const auto revision=damage_enabled?graphics::validate_ui_canvas(canvas,width,height):0;
        const bool surface_matches=same_canvas&&(!damage_enabled||revision==last_revision);
        if(!force&&!redraw&&surface_matches){if(!damage_enabled)graphics::validate_ui_canvas(canvas,width,height);++paint_hits;return false;}
        const auto area=[](Rect b){return static_cast<std::uint64_t>(b.width)*b.height;};
        const auto regions=multi_damage.regions();
        std::uint64_t planned=area(damage);
        if(multi_damage_enabled){planned=0;for(auto r:regions)planned+=static_cast<std::uint64_t>(r.width)*r.height;}
        const bool partial=damage_enabled&&!force&&!full_damage&&surface_matches&&planned>0&&planned<=area({0,0,width,height})/2;
        const auto hits_damage=[&](Rect clip){
            if(!partial)return true;
            if(!multi_damage_enabled)return intersection(clip,damage).width>0;
            for(auto r:regions)if(intersection(clip,{r.x,r.y,r.width,r.height}).width>0)return true;
            return false;
        };
        paint.clear();paint_clips.clear();image_paint.clear();rounded_paint.clear();
        // A large scrolling list may have only a few visible widgets.
        // Keep paint storage proportional to what is actually emitted.
        if(!partial&&visible.empty())paint.reserve(widgets.size());
        auto style_it=styles.begin();
        for(const auto& w:widgets){
            if(hidden_count&&nodes[w.id].effective_hidden())continue;
            const auto b=nodes[w.id].bounds,clip=visible_bounds(w.id);
            if(!visible.empty()&&(!clip.width||!clip.height))continue;
            if(!hits_damage(clip))continue;
            while(style_it!=styles.end()&&style_it->id<w.id)++style_it;
            const auto* custom=style_it!=styles.end()&&style_it->id==w.id?&style_it->value:nullptr;
            const auto choose=[custom](std::size_t slot,Color inherited){
                return custom&&(custom->mask&(1u<<slot))?custom->colors[slot]:inherited;
            };
            const auto& s=w.spec;
            const bool field=s.kind==WidgetKind::TextField;
            const auto range_kind=s.kind==WidgetKind::Slider?UiRangeKind::Slider:
                                  s.kind==WidgetKind::Progress?UiRangeKind::Progress:
                                  s.kind==WidgetKind::SpinBox?UiRangeKind::SpinBox:UiRangeKind::None;
            const bool control=s.kind==WidgetKind::Button||toggle_kind(s.kind)||exclusive_kind(s.kind)||field||range_kind!=UiRangeKind::None;
            Color background=choose(0,s.kind==WidgetKind::Panel||s.kind==WidgetKind::Image||(s.kind==WidgetKind::Tab&&s.checked)?colors.panel:colors.button);
            if(control){
                if(!s.enabled)background=choose(3,colors.disabled);
                else if(w.id==hover)background=choose(1,colors.hover);
                else if(w.id==focus)background=choose(2,colors.focus);
            }
            std::string_view visible=s.label;int caret=-1,scroll=0;
            Selection selection{0,0};
            // Preserve legacy multiline/malformed-label rendering by using
            // the bitmap fallback for those labels.
            const bool wrapped=s.kind==WidgetKind::WrappedParagraph;
            const bool paragraph=s.kind==WidgetKind::Paragraph||wrapped;
            const auto selected=font_id&&(paragraph||detail::single_line_utf8(visible))?font_id:0;
            const auto paint_align=paragraph?static_cast<UiTextAlign>(static_cast<unsigned>(s.text_align)+3):s.text_align;
            if(field&&w.id==focus){
                selection=w.range();
                if(selected){
                    const int pos=font::visual_caret(selected,visible,w.cursor,w.trailing).x;
                    const int max_px=std::max(0,b.width-10);
                    scroll=std::max(0,pos-max_px);caret=pos-scroll;
                    if(drag==w.id)drag_scroll=scroll;
                }else{
                    const int cell=6*colors.scale;
                    const int max_col=std::max(0,(b.width-10)/cell);
                    int column=w.ascii?w.cursor:0;
                    if(!w.ascii)for(std::size_t p=0;p<w.cursor;p+=detail::utf8_width(visible,p))++column;
                    const int original_col=column;
                    if(w.ascii&&column>max_col){visible.remove_prefix(static_cast<std::size_t>(column-max_col));column=max_col;}
                    else while(column>max_col){visible.remove_prefix(detail::utf8_width(visible,0));--column;}
                    caret=column;
                    if(drag==w.id)drag_scroll=(original_col-column)*cell;
                    const auto prefix=s.label.size()-visible.size();
                    selection.begin=std::max(selection.begin,prefix)-prefix;
                    selection.end=std::max(selection.end,prefix)-prefix;
                }
            }
            Color foreground=choose(4,colors.foreground);
            if(field&&s.label.empty()&&!placeholders.empty()){
                const auto hint=placeholder_at(w.id);
                if(hint!=placeholders.end()&&hint->id==w.id){
                    // The caret and selection above were computed from the
                    // actual empty value; only the paint text is replaced.
                    visible=hint->text;
                    const auto muted=[](int fg,int bg){return static_cast<std::uint8_t>((3*fg+2*bg)/5);};
                    foreground={muted(foreground.r,background.r),muted(foreground.g,background.g),muted(foreground.b,background.b)};
                }
            }
            paint.push_back(UiPaint{b.x,b.y,b.width,b.height,background,foreground,choose(5,colors.accent),visible,
                s.kind!=WidgetKind::Label&&!paragraph,w.id==focus,s.kind==WidgetKind::CheckBox,s.checked,caret,selected,scroll,
                static_cast<std::uint16_t>(selection.begin),static_cast<std::uint16_t>(selection.end),
                static_cast<std::uint16_t>(wrapped?1:range_kind==UiRangeKind::None?0:w.cursor),range_kind,s.enabled,paint_align,s.kind==WidgetKind::Radio,s.kind==WidgetKind::Tab,s.kind==WidgetKind::Disclosure,s.kind==WidgetKind::Switch});
            if(custom&&(custom->corner_radius||custom->border_width)&&s.kind!=WidgetKind::Label&&!paragraph&&s.kind!=WidgetKind::Image)
                rounded_paint.push_back({paint.size()-1,custom->corner_radius,custom->border_width,custom->border});
            if(!scroll_states.empty())paint_clips.push_back({clip.x,clip.y,clip.width,clip.height});
            if(s.kind==WidgetKind::Image&&clip.width&&clip.height){
                const auto image=image_at(w.id);
                if(image!=images.end()&&image->id==w.id)
                    image_paint.push_back({paint.size()-1,image->source,image->fit,image->opacity,
                        static_cast<std::uint32_t>(image-images.begin()),0,image->region});
            }
        }
        // Scrollbars use the same clipped paint commands as panels. Their
        // reserved gutters never overlap descendant content, and only
        // visible track/thumb rectangles consume paint storage.
        const auto emit_bar=[&](Rect b,Rect ancestor,Color color){
            const auto clip=intersection(b,ancestor);
            if(!clip.width||!clip.height)return;
            if(!hits_damage(clip))return;
            paint.push_back(UiPaint{b.x,b.y,b.width,b.height,color,colors.foreground,colors.accent,
                             {},true,false,false,false});
            paint_clips.push_back({clip.x,clip.y,clip.width,clip.height});
        };
        if(bar_count)for(const auto& s:scroll_states){
            if(!s.scrollbar)continue;
            const auto bar=bar_geometry(s);
            if(!bar.track.width)continue;
            const auto ancestor=visible_bounds(s.id);
            emit_bar(bar.track,ancestor,colors.disabled);
            emit_bar(bar.thumb,ancestor,colors.accent);
        }
        // UI registry -> graphics registry is the only lock order. The
        // renderer never calls back into the UI registry. No text copies.
        const auto painted=partial&&multi_damage_enabled?
            graphics::paint_ui_regions(canvas,width,height,colors.background,colors.scale,paint,regions,last_revision,paint_clips,image_paint,rounded_paint):
            graphics::paint_ui(canvas,width,height,colors.background,colors.scale,paint,
                partial?std::optional<UiDamage>{{damage.x,damage.y,damage.width,damage.height}}:std::nullopt,
                partial?std::optional<std::uint64_t>{last_revision}:std::nullopt,paint_clips,image_paint,rounded_paint);
        // Another headless canvas writer may race the preflight. Retry
        // full, never leave an incomplete partial frame.
        if(!painted)return render(canvas,true);
        for(const auto& image:image_paint)images[image.tag].revision=image.revision;
        last_revision=*painted;
        last_paint_pixels=partial?planned:area({0,0,width,height});
        paint_pixels+=last_paint_pixels;if(partial)++partial_paints;
        last_canvas=canvas;redraw=false;full_damage=false;damage={};multi_damage.reset();++paint_passes;return true;
    }
};
class Registry {
public:
    std::mutex mutex;
    std::unordered_map<TreeHandle,Tree> trees;
    std::size_t total_nodes=0;
    TreeHandle next=1;
    Tree& get(TreeHandle h){
        auto it=trees.find(h);
        if(it==trees.end())throw std::runtime_error("Invalid or closed UI tree.");
        return it->second;
    }
};
Registry& registry(){static Registry r;return r;}
constexpr std::size_t max_total_nodes=32768;
}
TreeHandle create(Spec root){
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(r.trees.size()>=64||r.total_nodes>=max_total_nodes||
        r.next>static_cast<TreeHandle>(std::numeric_limits<int>::max()))
        throw std::runtime_error("UI tree capacity exceeded.");
    const auto id=r.next;
    r.trees.try_emplace(id,root);
    ++r.next;++r.total_nodes;return id;
}
NodeId add(TreeHandle h,NodeId parent,Spec s){
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(r.total_nodes>=max_total_nodes)throw std::runtime_error("UI global node capacity exceeded.");
    const auto id=r.get(h).add(parent,s);
    ++r.total_nodes;return id;
}
void set(TreeHandle h,NodeId id,Spec s){auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).set(id,s);}
std::size_t set_layouts(TreeHandle h,std::span<const LayoutUpdate> updates){
    if(updates.size()>max_nodes)throw std::runtime_error("UI layout batch exceeds 8192 updates.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    // Spec validity depends on the retained topology, widgets and scroll
    // model, none of which layout assignment changes. Validate the entire
    // request before changing any own visibility or geometry.
    for(const auto& update:updates){
        t.get(update.node);
        if(update.spec)t.validate_set(update.node,*update.spec);
    }
    std::size_t changed=0;
    for(const auto& update:updates){
        auto& n=t.nodes[update.node];
        bool different=false;
        if(update.spec)different=t.apply_set(n,*update.spec);
        if(update.shown)different=t.set_shown(n,*update.shown)||different;
        changed+=different;
    }
    return changed;
}
bool set_alignment(TreeHandle h,NodeId id,Alignment x,Alignment y){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_alignment(id,x,y);}
bool reorder(TreeHandle h,NodeId id,NodeId before){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).reorder(id,before);}
bool tab_order(TreeHandle h,std::span<const NodeId> order){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_tab_order(order);}
bool shown(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);return !r.get(h).get(id).own_hidden();
}
bool set_shown(TreeHandle h,NodeId id,bool visible){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_shown(id,visible);
}
void close(TreeHandle h){
    auto& r=registry();std::lock_guard lock(r.mutex);
    r.total_nodes-=r.get(h).nodes.size();r.trees.erase(h);
}
bool layout(TreeHandle h,int w,int height){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).layout(w,height);}
Rect rect(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    t.require_layout();return t.get(id).bounds;
}
Rect visible_rect(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    t.require_layout();t.get(id);return t.visible_bounds(id);
}
void scrollable(TreeHandle h,NodeId id,bool enabled){
    auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).configure_scroll(id,enabled);
}
ScrollInfo scroll_info(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    t.require_layout();t.get(id);auto* s=t.scroll_state(id);
    if(!s)throw std::runtime_error("UI node is not scrollable.");
    return {s->offset,s->maximum};
}
void virtual_rows(TreeHandle h,NodeId id,int count,int height){
    auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).configure_virtual(id,count,height);
}
VirtualRange virtual_range(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).visible_virtual_range(id);
}
bool virtual_start(TreeHandle h,NodeId id,int first){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_virtual_start(id,first);
}
bool virtual_scroll_to(TreeHandle h,NodeId id,int index,VirtualAlign align){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).scroll_virtual_to(id,index,align);
}
int virtual_index(TreeHandle h,NodeId id,NodeId descendant){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).logical_virtual_index(id,descendant);
}
bool set_scroll(TreeHandle h,NodeId id,int offset){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    t.require_layout();t.get(id);auto* s=t.scroll_state(id);
    if(!s)throw std::runtime_error("UI node is not scrollable.");
    offset=std::clamp(offset,0,s->maximum);
    if(offset==s->offset)return false;
    const int displacement=offset-s->offset;s->offset=offset;
    t.relayout_scroll(t.visible_bounds(id),id,displacement);return true;
}
bool reveal(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).reveal(id);
}
void scrollbar(TreeHandle h,NodeId id,bool enabled){
    auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).configure_scrollbar(id,enabled);
}
ScrollbarInfo scrollbar_info(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    t.require_layout();t.get(id);auto* s=t.scroll_state(id);
    if(!s)throw std::runtime_error("UI node is not scrollable.");
    return t.bar_geometry(*s);
}
NodeId hit(TreeHandle h,int x,int y){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);t.require_layout();
    return t.hit(x,y);
}
std::vector<AccessibleWidget> accessibility_snapshot(TreeHandle h,bool include_text_values){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);t.require_layout();
    std::vector<AccessibleWidget> result;result.reserve(std::min<std::size_t>(t.widgets.size(),128));
    std::vector<int> tab_positions;
    if(!t.tab_order_ids.empty()){
        tab_positions.assign(t.nodes.size(),-1);
        for(std::size_t i=0;i<t.tab_order_ids.size();++i)tab_positions[t.tab_order_ids[i]]=static_cast<int>(i);
    }
    int next_tab=0;
    for(const auto& w:t.widgets){
        if(t.nodes[w.id].effective_hidden())continue;
        const auto b=t.visible_bounds(w.id);if(b.width<=0||b.height<=0)continue;
        AccessibleWidget out;out.id=w.id;const auto parent=t.nodes[w.id].parent_index();
        out.parent=parent==no_parent?no_node:static_cast<NodeId>(parent);
        out.kind=w.spec.kind;out.bounds=b;out.enabled=w.spec.enabled;out.focusable=t.interactive(w);out.focused=t.focus==w.id;
        if(w.spec.kind==WidgetKind::TextField){
            const auto hint=t.placeholder_at(w.id);if(hint!=t.placeholders.end()&&hint->id==w.id)out.label=hint->text;
            if(include_text_values)out.text_value=w.spec.label;
        }else out.label=w.spec.label;
        if(toggle_kind(w.spec.kind)||exclusive_kind(w.spec.kind))out.checked=w.spec.checked;
        if(number_kind(w.spec.kind))out.range_value=w.cursor;
        if(out.focusable)out.tab_index=tab_positions.empty()?next_tab++:tab_positions[w.id];
        result.push_back(std::move(out));
    }
    return result;
}
static Stats tree_stats(const Tree& t){
    std::size_t label_bytes=0;
    for(const auto& w:t.widgets)label_bytes+=w.spec.label.size();
    std::size_t placeholder_bytes=0;
    for(const auto& hint:t.placeholders)placeholder_bytes+=hint.text.size();
    return {t.nodes.size(),t.nodes.capacity()*sizeof(Node),t.passes,t.hits,
        t.widgets.size(),t.widgets.capacity()*sizeof(Widget),t.paint.capacity()*sizeof(UiPaint),
        label_bytes,t.paint_passes,t.paint_hits,t.partial_paints,t.paint_pixels,t.last_paint_pixels,
        t.hit_groups.capacity()*sizeof(HitGroup)+t.hit_order.capacity()*sizeof(NodeId)+
        t.aligned_grids.capacity()*sizeof(AlignedGridIndex)+t.aligned_track_ends.capacity()*sizeof(int),
        t.scroll_states.capacity()*sizeof(ScrollState)+t.virtual_states.capacity()*sizeof(VirtualRows)+t.visible.capacity()*sizeof(Rect)+t.paint_clips.capacity()*sizeof(UiDamage),
        t.placeholders.capacity()*sizeof(Placeholder),placeholder_bytes,
        t.images.size(),t.images.capacity()*sizeof(ImageState),t.image_paint.capacity()*sizeof(UiImagePaint),
        t.radio_selections.size(),t.radio_selections.capacity()*sizeof(RadioSelection),
        t.tab_order_ids.capacity()*sizeof(NodeId),t.styles.size(),t.styles.capacity()*sizeof(Tree::StyledWidget),t.rounded_paint.capacity()*sizeof(UiRoundedPaint)};
}
Stats stats(TreeHandle h){
    auto& r=registry();std::lock_guard lock(r.mutex);return tree_stats(r.get(h));
}
Resources resources(){
    auto& r=registry();std::lock_guard lock(r.mutex);
    Resources out;out.count=r.trees.size();out.nodes=r.total_nodes;
    for(const auto& [id,tree]:r.trees){
        const auto s=tree_stats(tree);
        out.widgets+=s.widgets;out.label_bytes+=s.label_bytes;out.placeholder_bytes+=s.placeholder_bytes;
        out.vector_capacity_bytes+=s.capacity_bytes+s.widget_capacity_bytes+s.paint_capacity_bytes+
            s.hit_index_capacity_bytes+s.scroll_capacity_bytes+s.placeholder_capacity_bytes+
            s.image_capacity_bytes+s.image_paint_capacity_bytes+s.radio_group_capacity_bytes+
            s.tab_order_capacity_bytes+s.style_capacity_bytes+s.rounded_paint_capacity_bytes;
    }
    return out;
}
bool corner_radius(TreeHandle h,NodeId id,std::uint8_t radius){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_corner_radius(id,radius);
}
bool border(TreeHandle h,NodeId id,std::uint8_t width,Color color){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_border(id,width,color);
}
bool style(TreeHandle h,NodeId id,WidgetStyle value){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_style(id,value);
}
void widget(TreeHandle h,NodeId id,WidgetSpec s){
    auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).configure(id,std::move(s));
}
bool placeholder(TreeHandle h,NodeId id,std::string text){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).configure_placeholder(id,std::move(text));
}
bool image(TreeHandle h,NodeId id,Handle source,UiImageFit fit,std::uint8_t opacity){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).configure_image(id,source,{},fit,opacity);
}
bool image_region(TreeHandle h,NodeId id,Handle source,UiImageRegion region,UiImageFit fit,std::uint8_t opacity){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).configure_image(id,source,region,fit,opacity);
}
bool checked(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    auto it=t.widget_at(id);
    if(it==t.widgets.end()||it->id!=id||(!toggle_kind(it->spec.kind)&&!exclusive_kind(it->spec.kind)))
        throw std::runtime_error("UI checked state requires a checkbox, switch, radio button, tab or disclosure.");
    return it->spec.checked;
}
bool set_checked(TreeHandle h,NodeId id,bool value){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_checked(id,value);
}
std::size_t set_checks(TreeHandle h,std::span<const CheckedUpdate> updates){
    if(updates.size()>max_nodes)throw std::runtime_error("UI checked batch exceeds 8192 updates.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    // Preflight all nodes and reserve the largest possible exclusive-group
    // count before touching any state. Consecutive IDs retain a cheap lookup.
    std::array<std::uint16_t,max_nodes> indexes;
    std::bitset<max_nodes> new_groups;
    auto previous=t.widgets.end();
    for(std::size_t i=0;i<updates.size();++i){
        const auto u=updates[i];auto pos=t.widgets.end();
        if(previous!=t.widgets.end()){
            if(previous->id==u.node)pos=previous;
            else if(previous->id<u.node){auto next=previous+1;if(next!=t.widgets.end()&&next->id==u.node)pos=next;}
        }
        if(pos==t.widgets.end())pos=t.widget_at(u.node);
        if(pos==t.widgets.end()||pos->id!=u.node||(!toggle_kind(pos->spec.kind)&&!exclusive_kind(pos->spec.kind)))
            throw std::runtime_error("UI checked state requires a checkbox, switch, radio button, tab or disclosure.");
        indexes[i]=static_cast<std::uint16_t>(pos-t.widgets.begin());previous=pos;
        if(u.value&&exclusive_kind(pos->spec.kind)){
            const auto parent=t.nodes[u.node].parent_index();
            const auto group=t.radio_at(parent);
            if(group==t.radio_selections.end()||group->parent!=parent)new_groups.set(parent);
        }
    }
    const auto capacity=t.radio_selections.size()+new_groups.count();
    if(capacity>t.radio_selections.capacity())t.radio_selections.reserve(capacity);
    std::size_t changed=0;
    for(std::size_t i=0;i<updates.size();++i){
        auto& w=t.widgets[indexes[i]];
        if(exclusive_kind(w.spec.kind))changed+=t.select_radio(w.id,updates[i].value);
        else if(w.spec.checked!=updates[i].value){w.spec.checked=updates[i].value;t.invalidate(w.id);++changed;}
    }
    return changed;
}
bool enabled(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).require_widget(id).spec.enabled;
}
bool set_enabled(TreeHandle h,NodeId id,bool value){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_enabled(id,value);
}
std::size_t set_enabled_many(TreeHandle h,std::span<const EnabledUpdate> updates){
    if(updates.size()>max_nodes)throw std::runtime_error("UI enabled batch exceeds 8192 updates.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    std::array<std::uint16_t,max_nodes> indexes;
    t.batch_widgets(updates,indexes,[](const Widget&,const EnabledUpdate&){});
    std::size_t changed=0;
    for(std::size_t i=0;i<updates.size();++i)changed+=t.set_enabled(t.widgets[indexes[i]],updates[i].value);
    return changed;
}
bool set_label(TreeHandle h,NodeId id,std::string text){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);auto& w=t.require_widget(id);
    t.validate_label(w,text);return t.set_label(w,std::move(text));
}
std::size_t set_labels(TreeHandle h,std::vector<LabelUpdate> updates){
    if(updates.size()>max_nodes)throw std::runtime_error("UI label batch exceeds 8192 updates.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    std::array<std::uint16_t,max_nodes> indexes;
    t.batch_widgets(updates,indexes,[&](const Widget& w,const LabelUpdate& u){t.validate_label(w,u.text);});
    std::size_t changed=0;
    for(std::size_t i=0;i<updates.size();++i)changed+=t.set_label(t.widgets[indexes[i]],std::move(updates[i].text));
    return changed;
}
bool set_value(TreeHandle h,NodeId id,std::string_view value){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_value(id,value);
}
std::size_t set_values(TreeHandle h,std::vector<ValueUpdate> updates){
    if(updates.size()>max_nodes)throw std::runtime_error("UI value batch exceeds 8192 updates.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    std::array<std::uint16_t,max_nodes> indexes;
    t.batch_widgets(updates,indexes,[&](const Widget& w,const ValueUpdate& u){t.validate_value(w,u.text);});
    std::size_t changed=0;
    for(std::size_t i=0;i<updates.size();++i)changed+=t.set_value(t.widgets[indexes[i]],std::move(updates[i].text));
    return changed;
}
std::string value(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    auto it=t.widget_at(id);
    if(it==t.widgets.end()||it->id!=id||it->spec.kind!=WidgetKind::TextField)
        throw std::runtime_error("UI value requires a text field.");
    return it->spec.label;
}
Selection selection(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    auto it=t.widget_at(id);
    if(it==t.widgets.end()||it->id!=id||it->spec.kind!=WidgetKind::TextField)
        throw std::runtime_error("UI selection requires a text field.");
    return it->range();
}
bool set_selection(TreeHandle h,NodeId id,std::size_t anchor,std::size_t caret){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_selection(id,anchor,caret);
}
int number(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    auto it=t.widget_at(id);
    if(it==t.widgets.end()||it->id!=id||!number_kind(it->spec.kind))
        throw std::runtime_error("UI numeric value requires a slider, spin box or progress bar.");
    return it->cursor;
}
bool set_number(TreeHandle h,NodeId id,int value){
    if(value<0||value>ui_range_max)throw std::runtime_error("UI numeric value requires 0..1000.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    auto it=t.widget_at(id);
    if(it==t.widgets.end()||it->id!=id||!number_kind(it->spec.kind))
        throw std::runtime_error("UI numeric value requires a slider, spin box or progress bar.");
    return t.set_range(*it,value);
}
std::size_t set_numbers(TreeHandle h,std::span<const NumberUpdate> updates){
    if(updates.size()>max_nodes)throw std::runtime_error("UI numeric batch exceeds 8192 updates.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    // Preflight all values and targets before touching any widget. Dense
    // ascending IDs reuse the previous search position, while sparse or
    // unordered requests use the existing logarithmic lookup.
    std::array<std::uint16_t,max_nodes> indexes;
    auto previous=t.widgets.end();
    for(std::size_t i=0;i<updates.size();++i){
        const auto u=updates[i];
        if(u.value<0||u.value>ui_range_max)throw std::runtime_error("UI numeric value requires 0..1000.");
        auto pos=t.widgets.end();
        if(previous!=t.widgets.end()){
            if(previous->id==u.node)pos=previous;
            else if(previous->id<u.node){auto next=previous+1;if(next!=t.widgets.end()&&next->id==u.node)pos=next;}
        }
        if(pos==t.widgets.end())pos=t.widget_at(u.node);
        if(pos==t.widgets.end()||pos->id!=u.node||!number_kind(pos->spec.kind))
            throw std::runtime_error("UI numeric value requires a slider, spin box or progress bar.");
        indexes[i]=static_cast<std::uint16_t>(pos-t.widgets.begin());previous=pos;
    }
    std::size_t changed=0;
    for(std::size_t i=0;i<updates.size();++i)changed+=t.set_range(t.widgets[indexes[i]],updates[i].value);
    return changed;
}
font::CaretPosition caret(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    auto it=t.widget_at(id);
    if(it==t.widgets.end()||it->id!=id||it->spec.kind!=WidgetKind::TextField)
        throw std::runtime_error("UI caret requires a text field.");
    if(t.font_id)return font::visual_caret(t.font_id,it->spec.label,it->cursor,it->trailing);
    int column=it->ascii?it->cursor:0;
    if(!it->ascii)for(std::size_t p=0;p<it->cursor;p+=detail::utf8_width(it->spec.label,p))++column;
    return {it->cursor,column*6*t.colors.scale,false};
}
bool edit(TreeHandle h,std::span<const TextEdit> events){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).edit(events);
}
void set_font(TreeHandle h,font::Handle value){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    if(value)font::validate(value);
    if(t.font_id!=value){t.drag=no_node;t.font_id=value;for(auto& w:t.widgets){w.trailing=false;w.anchor_trailing=false;}t.invalidate_all();}
}
void damage_repaint(TreeHandle h,bool enabled){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    if(t.damage_enabled!=enabled){t.damage_enabled=enabled;t.invalidate_all();}
}
void multi_damage_repaint(TreeHandle h,bool enabled){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    if(t.multi_damage_enabled!=enabled){t.multi_damage_enabled=enabled;t.invalidate_all();}
}
void pointer_caret(TreeHandle h,bool enabled){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);t.pointer_caret_enabled=enabled;if(!enabled)t.drag=no_node;
}
void focus_reveal(TreeHandle h,bool enabled){
    auto& r=registry();std::lock_guard lock(r.mutex);r.get(h).configure_focus_reveal(enabled);
}
NodeId focused(TreeHandle h){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).focused();
}
bool set_focus(TreeHandle h,NodeId id,bool reveal_target){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).set_focus(id,reveal_target);
}
void theme(TreeHandle h,Theme value){
    if(value.scale<1||value.scale>4)throw std::runtime_error("UI theme text scale requires 1..4.");
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    if(t.colors!=value){t.drag=no_node;t.colors=value;t.invalidate_all();}
}
Event dispatch(TreeHandle h,PointerInput input,int tab,bool activate){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).dispatch(input,tab,activate);
}
OrderedResult dispatch_events(TreeHandle h,int x,int y,std::span<const UiInputEvent> events,bool overflow){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).dispatch_events(x,y,events,overflow);
}
WindowPollResult poll_window(TreeHandle h,Handle window){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    // UI -> graphics is already the renderer lock order. Validate layout
    // before draining the SDL queue, and release graphics before dispatch.
    t.require_layout();
    if(t.damage_enabled&&t.last_canvas==window&&graphics::validate_ui_canvas(window,t.width,t.height)!=t.last_revision)
        t.invalidate_all();
    auto input=graphics::poll_ui(window,t.width,t.height);
    WindowPollResult result;
    result.quit=input.quit;result.overflow=input.ui_overflow;result.exposed=input.exposed;
    result.resized=input.resized;result.resize_blocked=input.resize_blocked;
    result.width=input.width;result.height=input.height;
    if(input.resized)t.layout(input.width,input.height);
    result.mouse_x=input.mouse_x;result.mouse_y=input.mouse_y;
    if(input.quit){
        t.drag=no_node;
        result.ui.focus=t.focus;result.ui.hover=t.hover;result.ui.redraw=t.redraw;
    }else result.ui=t.dispatch_events(input.mouse_x,input.mouse_y,input.ui_events,input.ui_overflow,window);
    return result;
}
WindowPollResult wait_window(TreeHandle h,Handle window,int timeout_ms){
    if(timeout_ms<0||timeout_ms>1000)throw std::runtime_error("UI wait timeout requires 0..1000 milliseconds.");
    int width,height;bool idle;
    {
        auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
        t.require_layout();width=t.width;height=t.height;
        t.refresh_images();
        idle=!t.redraw&&t.last_canvas==window&&(!t.damage_enabled||
            graphics::validate_ui_canvas(window,width,height)==t.last_revision);
    }
    // Don't keep the tree registry locked while waiting, either. A first
    // or dirty frame is processed immediately; only a clean form sleeps.
    if(idle)graphics::wait_ui_event(window,width,height,timeout_ms);
    return poll_window(h,window);
}
bool render(TreeHandle h,Handle canvas,bool force){
    auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).render(canvas,force);
}
}
