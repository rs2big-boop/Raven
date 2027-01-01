#include "raven/graphics/ui.hpp"

#include <algorithm>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace raven::graphics::ui {
namespace {
void validate(Spec s){
    if(s.direction!=Direction::Leaf&&s.direction!=Direction::Row&&s.direction!=Direction::Column)
        throw std::runtime_error("Invalid UI direction.");
    for(int value:{s.min_width,s.min_height,s.weight,s.padding,s.gap})
        if(value<0||value>max_dimension)throw std::runtime_error("UI dimensions and weights require 0..4096.");
}
struct Node {
    Spec spec;
    // Intrusive sibling links keep the tree in one contiguous vector; no
    // per-node child allocations and no recursive traversal.
    NodeId first=no_node,last=no_node,next=no_node;
    std::uint32_t children=0;
    int measured_width=0,measured_height=0;
    Rect bounds{};
};
struct Tree {
    std::vector<Node> nodes;
    bool dirty=true;
    int width=-1,height=-1;
    std::uint64_t passes=0,hits=0;

    explicit Tree(Spec root){validate(root);nodes.push_back(Node{root});}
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
        nodes.push_back(Node{s});
        auto& p=nodes[parent];
        if(p.last!=no_node)nodes[p.last].next=child;
        else p.first=child;
        p.last=child;++p.children;dirty=true;
        return child;
    }
    void set(NodeId id,Spec s){
        validate(s);
        auto& node=get(id);
        if(s.direction==Direction::Leaf&&node.children)
            throw std::runtime_error("A node with children cannot become a leaf.");
        if(node.spec!=s){node.spec=s;dirty=true;}
    }
    void require_layout() const {
        if(dirty||width<0)throw std::runtime_error("UI layout is dirty; call gfx_ui_layout first.");
    }
    bool layout(int w,int h){
        if(w<0||h<0||w>max_dimension||h>max_dimension)
            throw std::runtime_error("UI viewport dimensions require 0..4096.");
        if(!dirty&&w==width&&h==height){++hits;return false;}
        // Bottom-up measurement. Parent IDs always precede their children.
        for(std::size_t i=nodes.size();i-->0;){
            auto& n=nodes[i];const bool row=n.spec.direction==Direction::Row;
            int along=0,across=0;
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                const auto& c=nodes[child];
                along+=row?c.measured_width:c.measured_height;
                across=std::max(across,row?c.measured_height:c.measured_width);
            }
            if(n.children){
                along+=static_cast<int>(n.children-1)*n.spec.gap+2*n.spec.padding;
                across+=2*n.spec.padding;
            }
            n.measured_width=std::max(n.spec.min_width,row?along:across);
            n.measured_height=std::max(n.spec.min_height,row?across:along);
        }
        nodes[0].bounds={0,0,w,h};
        // Top-down layout. Child rectangles never exceed parent content;
        // undersized layouts shrink minimums proportionally and exactly.
        for(auto& n:nodes){
            if(!n.children)continue;
            const bool row=n.spec.direction==Direction::Row;
            const auto b=n.bounds;
            const int px=std::min(n.spec.padding,b.width/2),py=std::min(n.spec.padding,b.height/2);
            const int cw=b.width-2*px,ch=b.height-2*py;
            const int main=row?cw:ch,cross=row?ch:cw;
            const int gap=n.children>1?std::min(n.spec.gap,main/static_cast<int>(n.children-1)):0;
            const int avail=main-gap*static_cast<int>(n.children-1);
            std::int64_t wanted=0,weights=0;
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                const auto& c=nodes[child];
                wanted+=row?c.measured_width:c.measured_height;weights+=c.spec.weight;
            }
            const bool shrink=wanted>avail;
            const int extra=shrink?0:avail-static_cast<int>(wanted);
            std::int64_t prefix=0,distributed=0;
            int cursor=row?b.x+px:b.y+py;
            for(auto child=n.first;child!=no_node;child=nodes[child].next){
                auto& c=nodes[child];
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
                c.bounds=row?Rect{cursor,b.y+py,extent,cross}:Rect{b.x+px,cursor,cross,extent};
                cursor+=extent+gap;
            }
        }
        width=w;height=h;dirty=false;++passes;return true;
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
void close(TreeHandle h){
    auto& r=registry();std::lock_guard lock(r.mutex);
    r.total_nodes-=r.get(h).nodes.size();r.trees.erase(h);
}
bool layout(TreeHandle h,int w,int height){auto& r=registry();std::lock_guard lock(r.mutex);return r.get(h).layout(w,height);}
Rect rect(TreeHandle h,NodeId id){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    t.require_layout();return t.get(id).bounds;
}
NodeId hit(TreeHandle h,int x,int y){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);t.require_layout();
    // Siblings are disjoint; newer descendants follow their ancestors.
    for(std::size_t i=t.nodes.size();i-->0;){
        const auto b=t.nodes[i].bounds;
        if(x>=b.x&&y>=b.y&&x<b.x+b.width&&y<b.y+b.height)return static_cast<NodeId>(i);
    }
    return no_node;
}
Stats stats(TreeHandle h){
    auto& r=registry();std::lock_guard lock(r.mutex);auto& t=r.get(h);
    return {t.nodes.size(),t.nodes.capacity()*sizeof(Node),t.passes,t.hits};
}
}
