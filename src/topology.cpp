#include "topology.h"

#include <algorithm>

BalancedTopology::~BalancedTopology() {
    destroy_subtree(root_);
    root_ = nullptr;
    index_.clear();
}

void BalancedTopology::destroy_subtree(TreeNode* node) {
    if (!node) return;
    destroy_subtree(node->left);
    destroy_subtree(node->right);
    delete node;
}

bool BalancedTopology::exists(int id) const {
    return index_.find(id) != index_.end();
}

TreeNode* BalancedTopology::find(int id) const {
    auto it = index_.find(id);
    return (it == index_.end()) ? nullptr : it->second;
}

bool BalancedTopology::get_path(int id, std::string& path_out) const {
    TreeNode* cur = find(id);
    if (!cur) return false;
    std::string rev;
    while (cur->parent != nullptr) {
        if (cur->parent->left == cur) {
            rev.push_back('L');
        } else {
            rev.push_back('R');
        }
        cur = cur->parent;
    }
    std::reverse(rev.begin(), rev.end());
    path_out = rev.empty() ? "." : rev;
    return true;
}

void BalancedTopology::update_sizes_up(TreeNode* node) {
    while (node) {
        int ls = node->left ? node->left->subtree_size : 0;
        int rs = node->right ? node->right->subtree_size : 0;
        node->subtree_size = 1 + ls + rs;
        node = node->parent;
    }
}

InsertPlan BalancedTopology::plan_insert() const {
    InsertPlan plan;
    if (!root_) {
        plan.is_root = true;
        plan.parent_id = -1;
        plan.parent_path = ".";
        plan.side = 'L';
        return plan;
    }

    TreeNode* cur = root_;
    std::string path;
    while (true) {
        if (!cur->left) {
            plan.is_root = false;
            plan.parent_id = cur->id;
            plan.parent_path = path.empty() ? "." : path;
            plan.side = 'L';
            return plan;
        }
        if (!cur->right) {
            plan.is_root = false;
            plan.parent_id = cur->id;
            plan.parent_path = path.empty() ? "." : path;
            plan.side = 'R';
            return plan;
        }
        // Топология 4 - вставка в наименьшее левое поддерево
        if (cur->left->subtree_size <= cur->right->subtree_size) {
            path.push_back('L');
            cur = cur->left;
        } else {
            path.push_back('R');
            cur = cur->right;
        }
    }
}

void BalancedTopology::commit_insert(int id, unsigned long pid, int port, const InsertPlan& plan) {
    TreeNode* node = new TreeNode();
    node->id = id;
    node->pid = pid;
    node->port = port;
    node->subtree_size = 1;

    if (plan.is_root) {
        root_ = node;
    } else {
        TreeNode* parent = find(plan.parent_id);
        node->parent = parent;
        if (plan.side == 'L') {
            parent->left = node;
        } else {
            parent->right = node;
        }
        update_sizes_up(parent);
    }
    index_[id] = node;
}

TreeNode* BalancedTopology::pick_leaf_from_larger_subtree(TreeNode* node) {
    TreeNode* cur = node;
    while (cur->left || cur->right) {
        int ls = cur->left ? cur->left->subtree_size : 0;
        int rs = cur->right ? cur->right->subtree_size : 0;
        if (ls >= rs && cur->left) {
            cur = cur->left;
        } else {
            cur = cur->right;
        }
    }
    return cur;
}

RemovePlan BalancedTopology::plan_remove(int id) const {
    RemovePlan plan;
    TreeNode* x = find(id);
    if (!x) return plan;

    plan.valid = true;
    plan.target_id = id;
    get_path(id, plan.target_path);

    auto make_parent_attach = [&](int new_port) -> RelinkStep {
        RelinkStep s;
        if (!x->parent) {
            s.is_control_root = true;
            s.new_port = new_port;
        } else {
            s.is_control_root = false;
            s.target_node_id = x->parent->id;
            get_path(x->parent->id, s.target_path);
            s.side = (x->parent->left == x) ? 'L' : 'R';
            s.new_port = new_port;
        }
        return s;
    };

    // Случай 1 - узел является листом
    if (!x->left && !x->right) {
        plan.post_steps.push_back(make_parent_attach(0));
        return plan;
    }

    // Случай 2 - у узла один потомок
    if (!x->left || !x->right) {
        TreeNode* child = x->left ? x->left : x->right;
        plan.has_replacement = true;
        plan.replacement_id = child->id;
        get_path(child->id, plan.replacement_path);
        plan.post_steps.push_back(make_parent_attach(child->port));
        return plan;
    }

    // Случай 3 - у узла два потомка, поднимаем лист из большего поддерева
    TreeNode* leaf = pick_leaf_from_larger_subtree(x);
    plan.has_replacement = true;
    plan.replacement_id = leaf->id;
    get_path(leaf->id, plan.replacement_path);

    // До завершения x отсоединяем выбранный лист от его старого родителя
    if (leaf != x->left && leaf != x->right) {
        RelinkStep detach_leaf;
        detach_leaf.target_node_id = leaf->parent->id;
        get_path(leaf->parent->id, detach_leaf.target_path);
        detach_leaf.side = (leaf->parent->left == leaf) ? 'L' : 'R';
        detach_leaf.new_port = 0;
        plan.pre_steps.push_back(detach_leaf);
    }

    // После завершения x подключаем родителя x (или корень) к листу
    plan.post_steps.push_back(make_parent_attach(leaf->port));

    // Затем подключаем к листу бывших потомков узла x
    if (leaf != x->left) {
        RelinkStep attach_l;
        attach_l.target_node_id = leaf->id;
        attach_l.target_path = plan.target_path;
        attach_l.side = 'L';
        attach_l.new_port = x->left->port;
        plan.post_steps.push_back(attach_l);
    }
    if (leaf != x->right) {
        RelinkStep attach_r;
        attach_r.target_node_id = leaf->id;
        attach_r.target_path = plan.target_path;
        attach_r.side = 'R';
        attach_r.new_port = x->right->port;
        plan.post_steps.push_back(attach_r);
    }

    return plan;
}

void BalancedTopology::commit_remove(int id, const RemovePlan& plan) {
    TreeNode* x = find(id);
    if (!x) return;

    TreeNode* x_parent = x->parent;
    bool is_left = (x_parent && x_parent->left == x);

    auto set_parent_child = [&](TreeNode* new_child) {
        if (!x_parent) {
            root_ = new_child;
        } else if (is_left) {
            x_parent->left = new_child;
        } else {
            x_parent->right = new_child;
        }
        if (new_child) {
            new_child->parent = x_parent;
        }
    };

    if (!x->left && !x->right) {
        set_parent_child(nullptr);
        update_sizes_up(x_parent);
    } else if (!x->left || !x->right) {
        TreeNode* child = x->left ? x->left : x->right;
        set_parent_child(child);
        update_sizes_up(x_parent);
    } else {
        TreeNode* leaf = find(plan.replacement_id);
        if (leaf == x->left) {
            leaf->right = x->right;
            x->right->parent = leaf;
            set_parent_child(leaf);
            update_sizes_up(leaf);
        } else if (leaf == x->right) {
            leaf->left = x->left;
            x->left->parent = leaf;
            set_parent_child(leaf);
            update_sizes_up(leaf);
        } else {
            TreeNode* old_p = leaf->parent;
            if (old_p->left == leaf) old_p->left = nullptr;
            else old_p->right = nullptr;
            update_sizes_up(old_p);

            leaf->left = x->left;
            leaf->right = x->right;
            x->left->parent = leaf;
            x->right->parent = leaf;
            set_parent_child(leaf);
            update_sizes_up(leaf);
        }
    }

    index_.erase(id);
    delete x;
}
