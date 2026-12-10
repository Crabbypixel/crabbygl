#include "player/Inventory.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>

// Updates hotbar cursor.
void Inventory::Scroll(int delta) noexcept
{
	m_hotbarIndex = (m_hotbarIndex + delta + HOTBAR_SIZE) % HOTBAR_SIZE;
}

bool Inventory::AddBlock(BlockType type)
{
	// Try adding to the current hotbar index.
	if (m_slots[m_hotbarIndex].IsEmpty())
	{
		m_slots[m_hotbarIndex] = { type, 1 };
		return true;
	}

	// If already present
	for (int i = 0; i < INVENTORY_SIZE; ++i)
	{
		auto& slot = m_slots[i];

		if (slot.type == type)
		{
			if (i < HOTBAR_SIZE)
				m_hotbarIndex = i;
			else
				std::swap(slot, m_slots[m_hotbarIndex]);

			return true;
		}
	}

	// If not present, add new.
	for (int i = 0; i < INVENTORY_SIZE; ++i)
	{
		auto& slot = m_slots[i];

		if (slot.IsEmpty())
		{
			slot.type = type;
			slot.count = 1;

			if (i < HOTBAR_SIZE)
				m_hotbarIndex = i;
			else
				std::swap(m_slots[i], m_slots[m_hotbarIndex]);

			return true;
		}
	}

	return false;	// full
}

void Inventory::RemoveFromSlot(int index)
{
	if (index < 0 || index >= INVENTORY_SIZE)
		return;

	m_slots[index] = {};
}

void Inventory::ClickSlot(int index) noexcept
{
	if (index < 0 || index >= INVENTORY_SIZE)
		return;

	std::swap(m_dragItem, m_slots[index]);
}

void Inventory::Dump() noexcept
{
	// Dump held item
	if (!m_dragItem.IsEmpty())
	{
		AddBlock(m_dragItem.type);
		m_dragItem = {};
	}
}

void Inventory::ClearHeld() noexcept
{
	m_dragItem = {};
}

std::expected<void, std::string> Inventory::Load(const std::string& filepath)
{
	m_saveFilePath = filepath;

	std::ifstream f(filepath, std::ios::binary);

	if (!f)
		return std::unexpected(std::format("can't open '{}' (first run?)", filepath));

	// Read into a scratch copy: a short or corrupt file must not leave m_slots half-overwritten.
	std::array<ItemStack, INVENTORY_SIZE> loaded{};
	f.read(reinterpret_cast<char*>(loaded.data()), INVENTORY_SIZE * sizeof(ItemStack));

	if (f.gcount() != static_cast<std::streamsize>(INVENTORY_SIZE * sizeof(ItemStack)))
		return std::unexpected(std::format("'{}' is {} bytes, expected {}", filepath, f.gcount(), INVENTORY_SIZE * sizeof(ItemStack)));

	// The file is raw bytes: a type past the registry would index BLOCK_DEFS out of bounds (UB).
	for (ItemStack& slot : loaded)
	{
		if (static_cast<uint8_t>(slot.type) >= static_cast<uint8_t>(BlockType::MAX_VALUE) || slot.count > MAX_STACK)
			return std::unexpected(std::format("'{}' has an invalid slot (type {}, count {})", filepath, static_cast<int>(slot.type), slot.count));

		if (slot.IsEmpty())
			slot = {};
	}

	m_slots = loaded;
	return {};
}

std::expected<void, std::string> Inventory::Save()
{
	// Create whatever folder the save path names, not a hard-coded one.
	const std::filesystem::path path(m_saveFilePath);

	std::error_code ec;
	if (path.has_parent_path())
		std::filesystem::create_directories(path.parent_path(), ec);

	if (ec)
		return std::unexpected(std::format("can't create '{}': {}", path.parent_path().string(), ec.message()));

	std::ofstream f(path, std::ios::binary);

	if (!f)
		return std::unexpected(std::format("can't open '{}' for writing", path.string()));

	f.write(reinterpret_cast<const char*>(m_slots.data()), INVENTORY_SIZE * sizeof(ItemStack));

	if (!f.good())
		return std::unexpected(std::format("write to '{}' failed", path.string()));

	return {};
}