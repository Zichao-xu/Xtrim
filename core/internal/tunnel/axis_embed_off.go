//go:build !axis_embed

package tunnel

// 没带 axis-tun 的构建（如本地 go test、拉不到发布资产时）：AXIS 出口不可选。
func axisEmbedded() []byte        { return nil }
func axisEmbeddedVersion() string { return "" }
