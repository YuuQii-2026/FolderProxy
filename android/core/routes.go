package main

import (
	"errors"
	"fmt"
	"strings"
)

// A shared exit must never be mutated to implement a policy override.
// Two policies can reuse the same generated proxy only if the entire path agrees.
type routeKey struct{ node, upstream string }
type routeTable struct {
	nodes                   map[string]node
	native, sources, labels map[string]string
	selected                map[routeKey]string
	proxies                 []node
	shared                  string
}

func indexRoutes(sources []source) (*routeTable, error) {
	t := &routeTable{nodes: map[string]node{}, native: map[string]string{}, sources: map[string]string{}, selected: map[routeKey]string{}, proxies: []node{}}
	for _, s := range sources {
		if s.ID == "" || strings.Contains(s.ID, "/") {
			return nil, errors.New("节点来源标识无效")
		}
		if _, dup := t.sources[s.ID]; dup {
			return nil, errors.New("节点来源重复")
		}
		t.sources[s.ID] = s.Label
		for _, n := range s.Nodes {
			name, _ := n["name"].(string)
			key := s.ID + "/" + name
			if name == "" || t.nodes[key] != nil {
				return nil, errors.New("节点名为空或重复")
			}
			t.nodes[key] = n
			if raw, ok := n["dialer-proxy"]; ok {
				front, ok := raw.(string)
				if !ok || front == "" || front == "DIRECT" || front == "REJECT" {
					return nil, errors.New("前置必须是同一来源内的节点名")
				}
				t.native[key] = s.ID + "/" + front
			}
		}
	}
	for key := range t.native {
		if _, err := t.path(key, t.native[key]); err != nil {
			return nil, err
		}
	}
	return t, nil
}

func (t *routeTable) path(out, front string) ([]string, error) {
	if t.nodes[out] == nil {
		return nil, errors.New("出口节点已失效，请重新选择")
	}
	path := []string{out}
	seen := map[string]bool{out: true}
	for key := front; key != ""; key = t.native[key] {
		if t.nodes[key] == nil {
			return nil, errors.New("前置节点已失效，请检查节点来源")
		}
		if seen[key] {
			return nil, errors.New("链路成环，请更换前置或出口")
		}
		if len(path) >= 16 {
			return nil, errors.New("单条链路最多支持 16 个节点")
		}
		path = append(path, key)
		seen[key] = true
	}
	return path, nil
}

func (t *routeTable) front(out, choice string) (string, error) {
	switch choice {
	case "":
		return t.native[out], nil
	case "inherit":
		return t.shared, nil
	case "off":
		return "", nil
	}
	if value, ok := strings.CutPrefix(choice, "via:"); ok && value != "" {
		return value, nil
	}
	return "", errors.New("无效的前置设置")
}
func (t *routeTable) setDefault(out, choice string) error {
	if choice == "inherit" {
		return errors.New("默认前置不能继承自身")
	}
	key, err := t.front(out, choice)
	if err != nil {
		return err
	}
	if key != "" && t.nodes[key] == nil {
		return errors.New("默认前置节点已失效")
	}
	t.shared = key
	return nil
}
func (t *routeTable) use(out, choice string) (string, error) {
	front, err := t.front(out, choice)
	if err != nil {
		return "", err
	}
	path, err := t.path(out, front)
	if err != nil {
		return "", err
	}
	prev := ""
	var names []string
	for i := len(path) - 1; i >= 0; i-- {
		key := routeKey{path[i], prev}
		if t.labels != nil {
			id, name, _ := strings.Cut(key.node, "/")
			names = append(names, nodeLabel(name, t.sources[id]))
		}
		if alias := t.selected[key]; alias != "" {
			prev = alias
			continue
		}
		alias := fmt.Sprintf("FP%d", len(t.proxies)+1)
		cp := node{}
		for k, v := range t.nodes[key.node] {
			if !strings.EqualFold(k, "dialer-proxy") {
				cp[k] = v
			}
		}
		cp["name"] = alias
		if prev != "" {
			cp["dialer-proxy"] = prev
		}
		t.proxies = append(t.proxies, cp)
		t.selected[key] = alias
		if t.labels != nil {
			label := strings.Join(names, " → ")
			if len(names) > 3 {
				label = names[0] + fmt.Sprintf(" → … (%d 跳) → ", len(names)) + names[len(names)-1]
			}
			t.labels[alias] = label
		}
		prev = alias
	}
	return prev, nil
}
