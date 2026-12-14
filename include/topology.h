#ifndef TOPOLOGY_H
#define TOPOLOGY_H

#include <string>
#include <unordered_map>
#include <vector>

struct TreeNode {
    int id = 0;
    unsigned long pid = 0;
    int port = 0;
    TreeNode* parent = nullptr;
    TreeNode* left = nullptr;
    TreeNode* right = nullptr;
    int subtree_size = 1;
};

struct InsertPlan {
    bool is_root = false;
    int parent_id = -1;
    std::string parent_path;
    char side = 'L';
};

struct RelinkStep {
    bool is_control_root = false; // true если управляющий узел переподключает корневой сокет
    int target_node_id = -1;      // идентификатор узла-получателя RELINK
    std::string target_path;      // путь маршрутизации до узла
    char side = 'L';              // 'L' или 'R'
    int new_port = 0;             // 0 означает отключение потомка
};

struct RemovePlan {
    bool valid = false;
    int target_id = -1;
    std::string target_path;
    bool has_replacement = false;
    int replacement_id = -1;
    std::string replacement_path;

    // Шаги перепривязки до отправки SHUTDOWN удаляемому узлу
    std::vector<RelinkStep> pre_steps;
    // Шаги перепривязки после завершения удаляемого узла
    std::vector<RelinkStep> post_steps;
};

class BalancedTopology {
public:
    BalancedTopology() = default;
    ~BalancedTopology();

    BalancedTopology(const BalancedTopology&) = delete;
    BalancedTopology& operator=(const BalancedTopology&) = delete;

    bool empty() const { return root_ == nullptr; }
    TreeNode* root() const { return root_; }
    bool exists(int id) const;
    TreeNode* find(int id) const;

    // Маршрут от корня до узла: "." для корня, иначе строка из 'L' и 'R'
    bool get_path(int id, std::string& path_out) const;

    // Топология 4: идеально сбалансированное бинарное дерево, вставка в наименьшее левое поддерево
    InsertPlan plan_insert() const;
    void commit_insert(int id, unsigned long pid, int port, const InsertPlan& plan);

    // Планирование удаления узла с сохранением связности оставшейся сети
    RemovePlan plan_remove(int id) const;
    void commit_remove(int id, const RemovePlan& plan);

private:
    TreeNode* root_ = nullptr;
    std::unordered_map<int, TreeNode*> index_;

    static void update_sizes_up(TreeNode* node);
    static TreeNode* pick_leaf_from_larger_subtree(TreeNode* node);
    static void destroy_subtree(TreeNode* node);
};

#endif // TOPOLOGY_H
