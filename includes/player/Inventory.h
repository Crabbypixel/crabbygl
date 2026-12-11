// Inventory: 36 slots (9 hotbar + 27 main), the selected hotbar slot and the item dragged by the
// mouse. Save/Load write the slots to disk as raw bytes.
#pragma once
#include "world/BlockRegistry.h"
#include "world/BlockType.h"

#include <glm/glm.hpp>

#include <array>
#include <cassert>
#include <expected>
#include <string>

struct ItemStack
{
	BlockType type = BlockType::AIR;
	uint8_t count = 0;		// not that important, placeholder for now
	[[nodiscard]] bool IsEmpty() const noexcept { return count == 0 || type == BlockType::AIR; }
};

// Inventory::Save / Load write the slots as raw bytes: the file format is exactly this layout.
static_assert(sizeof(ItemStack) == 2, "ItemStack layout changed: old inventory files no longer load");

class Inventory
{
public:
	static constexpr int HOTBAR_SIZE = 9;
	static constexpr int INVENTORY_SIZE = 36;
	static constexpr int MAX_STACK = 64;

	Inventory() = default;
	~Inventory() = default;

	[[nodiscard]] const ItemStack& GetDragItem() const noexcept { return m_dragItem; }
	[[nodiscard]] BlockType GetHeldBlock() const noexcept { return m_slots[m_hotbarIndex].IsEmpty() ? BlockType::AIR : m_slots[m_hotbarIndex].type; }
	[[nodiscard]] int GetHotbarIndex() const noexcept { return m_hotbarIndex; }
	[[nodiscard]] const ItemStack& At(int i) const noexcept { assert(i >= 0 && i < INVENTORY_SIZE); return m_slots[i]; }

	[[nodiscard]] bool IsOpen() const noexcept { return m_isOpen; }
	void Open() noexcept { m_isOpen = true; }
	void Close() noexcept { m_isOpen = false; }
	void Toggle() noexcept { m_isOpen = !m_isOpen; }

	bool AddBlock(BlockType type);
	void RemoveFromSlot(int index);
	void Scroll(int delta) noexcept;
	void ClickSlot(int index) noexcept;
	void Dump() noexcept;
	void ClearHeld() noexcept;
	void GiveStarterKit() noexcept;		// overwrites all slots; used when there is no save file

	// Both fail softly (the caller logs and plays on).
	[[nodiscard]] std::expected<void, std::string> Load(const std::string& filepath);
	[[nodiscard]] std::expected<void, std::string> Save();

private:
	std::array<ItemStack, INVENTORY_SIZE> m_slots{};
	ItemStack m_dragItem{};
	int m_hotbarIndex = 0;
	bool m_isOpen = false;

	std::string m_saveFilePath;
};