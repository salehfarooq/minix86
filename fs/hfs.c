#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <fs/hfs.h>
#include <driver/block.h>
#include <mm/kheap.h>

// Private structures
struct hfs_state
{
	block_device_t *dev;
	struct superblock sb;

	uint32_t *block_bitmap;
	uint32_t *inode_bitmap;
};

struct inode_info
{
	uint32_t inode_number;
	struct inode inode;
};

// defines the HFS filesystem type
fs_type_t hfs_fs_type = {
	.fs_name = "hfs",

	.vfs_ops = {
		.mount = hfs_mount,
		.unmount = hfs_unmount}};

static vnode_ops_t hfs_vnode_ops =
	{
		.open = hfs_open,
		.close = hfs_close,
		.read = hfs_read,
		.write = hfs_write,
		.readdir = NULL,
		.create = hfs_create,
		.mkdir = hfs_mkdir,
		.remove = hfs_remove};

// some helpers

static int32_t read_inode(struct hfs_state *state, uint32_t inode_num, struct inode *out)
{

	if (!state || !out)
		return -1;
	if (inode_num >= state->sb.s_inodes_count)
		return -1;

	uint32_t blk_idx = inode_num / INODES_PER_BLOCK;
	uint32_t blk_off = inode_num % INODES_PER_BLOCK;

	uint32_t lba = state->sb.s_inode_table_block_start + blk_idx;
	union block blk;
	if (blkread(state->dev, lba, &blk) != 0)
	{
		return -1;
	}

	memcpy(out, &blk.inodes[blk_off], sizeof(struct inode));
	return 0;
}

static void refresh_state(struct hfs_state *state)
{
	if (!state)
		return;
	union block blk;
	if (blkread(state->dev, 0, &blk) == 0)
	{
		memcpy(&state->sb, &blk.superblock, sizeof(struct superblock));
	}
	if (blkread(state->dev, state->sb.s_block_bitmap, &blk) == 0)
	{
		memcpy(state->block_bitmap, blk.bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
	}
	if (blkread(state->dev, state->sb.s_inode_bitmap, &blk) == 0)
	{
		memcpy(state->inode_bitmap, blk.bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
	}
}

static int strncmp(const char *s1, const char *s2, size_t n)
{

	for (size_t i = 0; i < n; i++)
	{
		unsigned char c1 = (unsigned char)s1[i];
		unsigned char c2 = (unsigned char)s2[i];
		if (c1 != c2)
		{
			return (int)(c1 - c2);
		}
		if (c1 == '\0' || c2 == '\0')
		{
			return 0;
		}
	}
	return 0;
}

static int32_t write_inode(struct hfs_state *state, uint32_t inode_num, struct inode *in)
{

	if (!state || !in)
		return -1;
	if (inode_num >= state->sb.s_inodes_count)
		return -1;

	uint32_t blk_idx = inode_num / INODES_PER_BLOCK;
	uint32_t blk_off = inode_num % INODES_PER_BLOCK;
	uint32_t lba = state->sb.s_inode_table_block_start + blk_idx;

	union block blk;
	if (blkread(state->dev, lba, &blk) != 0)
	{
		return -1;
	}

	memcpy(&blk.inodes[blk_off], in, sizeof(struct inode));

	if (blkwrite(state->dev, lba, &blk) != 0)
	{
		return -1;
	}

	return 0;
}

static int32_t directory_lookup(struct hfs_state *state, struct inode *dir_inode, const char *name, uint32_t *inode_num_out, struct inode *inode_out)
{

	if (!dir_inode || !name)
		return -1;
	if (!dir_inode->i_is_directory)
		return -1;

	union block blk;

	for (uint32_t i = 0; i < INODE_DIRECT_POINTERS; i++)
	{
		if (dir_inode->i_direct_pointers[i] == 0)
			continue;

		if (blkread(state->dev, dir_inode->i_direct_pointers[i], &blk) != 0)
		{
			return -1;
		}

		for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
		{
			struct directory_entry *ent = &blk.directory_block.entries[j];
			if (ent->inode_number != 0 &&
				strncmp(ent->name, name, DIRECTORY_NAME_SIZE) == 0)
			{

				if (inode_num_out)
					*inode_num_out = ent->inode_number;
				if (inode_out)
				{
					read_inode(state, ent->inode_number, inode_out);
				}
				return 0;
			}
		}
	}

	if (dir_inode->i_single_indirect_pointer)
	{
		if (blkread(state->dev, dir_inode->i_single_indirect_pointer, &blk) != 0)
		{
			return -1;
		}
		for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK; p++)
		{
			if (blk.pointers[p] == 0)
				continue;
			if (blkread(state->dev, blk.pointers[p], &blk) != 0)
			{
				return -1;
			}
			for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
			{
				struct directory_entry *ent = &blk.directory_block.entries[j];
				if (ent->inode_number != 0 &&
					strncmp(ent->name, name, DIRECTORY_NAME_SIZE) == 0)
				{
					if (inode_num_out)
						*inode_num_out = ent->inode_number;
					if (inode_out)
					{
						read_inode(state, ent->inode_number, inode_out);
					}
					return 0;
				}
			}
		}
	}

	return -1;
}

static int32_t clear_dir_tree(struct hfs_state *state, uint32_t inode_num, struct inode *in)
{

	if (!state || !in)
		return -1;

	union block blk;
	if (in->i_is_directory)
	{
		// walk children and wipe them first
		for (uint32_t i = 0; i < INODE_DIRECT_POINTERS; i++)
		{
			if (in->i_direct_pointers[i] == 0)
				continue;
			if (blkread(state->dev, in->i_direct_pointers[i], &blk) != 0)
			{
				return -1;
			}
			for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
			{
				struct directory_entry *ent = &blk.directory_block.entries[j];
				if (ent->inode_number != 0)
				{
					struct inode child;
					read_inode(state, ent->inode_number, &child);
					clear_dir_tree(state, ent->inode_number, &child);
					ent->inode_number = 0;
					ent->name[0] = '\0';
				}
			}
			blkwrite(state->dev, in->i_direct_pointers[i], &blk);
		}

		if (in->i_single_indirect_pointer)
		{
			union block ptrblk;
			if (blkread(state->dev, in->i_single_indirect_pointer, &ptrblk) != 0)
			{
				return -1;
			}
			for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK; p++)
			{
				if (ptrblk.pointers[p] == 0)
					continue;
				if (blkread(state->dev, ptrblk.pointers[p], &blk) != 0)
				{
					return -1;
				}
				for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
				{
					struct directory_entry *ent = &blk.directory_block.entries[j];
					if (ent->inode_number != 0)
					{
						struct inode child;
						read_inode(state, ent->inode_number, &child);
						clear_dir_tree(state, ent->inode_number, &child);
						ent->inode_number = 0;
						ent->name[0] = '\0';
					}
				}
				blkwrite(state->dev, ptrblk.pointers[p], &blk);
				state->block_bitmap[ptrblk.pointers[p] / 32] &=
					~(1 << (ptrblk.pointers[p] % 32));
			}
			state->block_bitmap[in->i_single_indirect_pointer / 32] &=
				~(1 << (in->i_single_indirect_pointer % 32));
			memset(&blk, 0, sizeof(blk));
			memcpy(blk.bitmap, state->block_bitmap,
				   FLAGS_PER_BLOCK * sizeof(uint32_t));
			blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
		}
	}

	for (uint32_t i = 0; i < INODE_DIRECT_POINTERS; i++)
	{
		if (in->i_direct_pointers[i])
		{
			state->block_bitmap[in->i_direct_pointers[i] / 32] &=
				~(1 << (in->i_direct_pointers[i] % 32));
			in->i_direct_pointers[i] = 0;
		}
	}

	if (in->i_single_indirect_pointer)
	{
		union block ptrblk;
		if (blkread(state->dev, in->i_single_indirect_pointer, &ptrblk) == 0)
		{
			for (uint32_t i = 0; i < INODE_INDIRECT_POINTERS_PER_BLOCK; i++)
			{
				if (ptrblk.pointers[i])
				{
					state->block_bitmap[ptrblk.pointers[i] / 32] &=
						~(1 << (ptrblk.pointers[i] % 32));
					ptrblk.pointers[i] = 0;
				}
			}
			blkwrite(state->dev, in->i_single_indirect_pointer, &ptrblk);
		}
		state->block_bitmap[in->i_single_indirect_pointer / 32] &=
			~(1 << (in->i_single_indirect_pointer % 32));
		in->i_single_indirect_pointer = 0;
	}

	in->i_size = 0;
	write_inode(state, inode_num, in);

	state->inode_bitmap[inode_num / 32] &= ~(1 << (inode_num % 32));
	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
	blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);

	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, state->block_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
	blkwrite(state->dev, state->sb.s_block_bitmap, &blk);

	return 0;
}

int32_t hfs_format(const char *device)
{

	if (!device)
	{
		return -1;
	}

	block_device_t *dev = blkdev_get_by_name(device);
	if (!dev)
	{
		return -1;
	}

	if (blkdev_get_block_size(dev) != BLOCK_SIZE)
	{
		return -1;
	}

	uint32_t total_blocks = blkdev_get_num_blocks(dev);
	if (total_blocks == 0)
	{
		return -1;
	}

	uint32_t max_blocks_supported = FLAGS_PER_BLOCK * 32;
	if (total_blocks > max_blocks_supported)
	{
		total_blocks = max_blocks_supported;
	}

	// choose number of inode blocks
	uint32_t num_inode_blocks = 32;
	if (num_inode_blocks > total_blocks)
	{
		num_inode_blocks = total_blocks;
	}

	// ensure we have room for metadata and at least one data block
	if (total_blocks <= 4)
	{
		return -1;
	}

	uint32_t max_inode_blocks = total_blocks - 4; // leave space for data
	if (num_inode_blocks > max_inode_blocks)
	{
		num_inode_blocks = max_inode_blocks;
	}
	if (num_inode_blocks == 0)
	{
		return -1;
	}

	struct superblock sb;
	memset(&sb, 0, sizeof(sb));

	sb.s_blocks_count = total_blocks;
	sb.s_inodes_count = INODES_PER_BLOCK * num_inode_blocks;
	if (sb.s_inodes_count > max_blocks_supported)
	{
		sb.s_inodes_count = max_blocks_supported;
	}
	sb.s_block_bitmap = 1;
	sb.s_inode_bitmap = 2;
	sb.s_inode_table_block_start = 3;
	sb.s_data_blocks_start = 3 + num_inode_blocks;
	sb.s_magic = HFS_MAGIC;

	// write superblock
	union block blk;
	memset(&blk, 0, sizeof(blk));
	memcpy(&blk.superblock, &sb, sizeof(sb));
	if (blkwrite(dev, 0, &blk) != 0)
	{
		return -1;
	}

	// initialize bitmaps in memory
	uint32_t block_bitmap[FLAGS_PER_BLOCK];
	uint32_t inode_bitmap[FLAGS_PER_BLOCK];
	memset(block_bitmap, 0, sizeof(block_bitmap));
	memset(inode_bitmap, 0, sizeof(inode_bitmap));

	// mark reserved blocks
	block_bitmap[0 / 32] |= (1 << (0 % 32)); // superblock
	block_bitmap[sb.s_block_bitmap / 32] |= (1 << (sb.s_block_bitmap % 32));
	block_bitmap[sb.s_inode_bitmap / 32] |= (1 << (sb.s_inode_bitmap % 32));

	for (uint32_t i = 0; i < num_inode_blocks; i++)
	{
		uint32_t bit = sb.s_inode_table_block_start + i;
		block_bitmap[bit / 32] |= (1 << (bit % 32));
	}

	// allocate root directory data block
	uint32_t root_block = sb.s_data_blocks_start;
	if (root_block >= sb.s_blocks_count)
	{
		return -1;
	}
	block_bitmap[root_block / 32] |= (1 << (root_block % 32));

	// mark root inode
	inode_bitmap[0 / 32] |= (1 << (0 % 32));

	// write block bitmap
	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, block_bitmap, sizeof(block_bitmap));
	if (blkwrite(dev, sb.s_block_bitmap, &blk) != 0)
	{
		return -1;
	}

	// write inode bitmap
	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, inode_bitmap, sizeof(inode_bitmap));
	if (blkwrite(dev, sb.s_inode_bitmap, &blk) != 0)
	{
		return -1;
	}

	// zero out inode table
	memset(&blk, 0, sizeof(blk));
	for (uint32_t i = 0; i < num_inode_blocks; i++)
	{
		if (blkwrite(dev, sb.s_inode_table_block_start + i, &blk) != 0)
		{
			return -1;
		}
	}

	// initialize root inode
	struct inode root_inode;
	memset(&root_inode, 0, sizeof(struct inode));
	root_inode.i_is_directory = 1;
	root_inode.i_direct_pointers[0] = root_block;
	root_inode.i_size = 0;

	// write root inode into table
	uint32_t inode_block = sb.s_inode_table_block_start;
	if (blkread(dev, inode_block, &blk) != 0)
	{
		return -1;
	}
	blk.inodes[0] = root_inode;
	if (blkwrite(dev, inode_block, &blk) != 0)
	{
		return -1;
	}

	// initialize root directory block
	memset(&blk, 0, sizeof(blk));
	if (blkwrite(dev, root_block, &blk) != 0)
	{
		return -1;
	}

	return 0;
}

// Mount filesystem
vfs *hfs_mount(const char *device)
{

	if (!device)
	{
		return NULL;
	}

	block_device_t *dev = blkdev_get_by_name(device);
	if (!dev)
	{
		return NULL;
	}

	if (blkdev_get_block_size(dev) != BLOCK_SIZE)
	{
		return NULL;
	}

	/* start fresh each time we mount */
	if (hfs_format(device) != 0)
	{
		return NULL;
	}

	union block blk;
	if (blkread(dev, 0, &blk) != 0)
	{
		return NULL;
	}

	struct superblock *sb = &blk.superblock;
	if (sb->s_magic != HFS_MAGIC)
	{
		return NULL;
	}

	// basic sanity
	if (sb->s_block_bitmap == 0 || sb->s_inode_bitmap == 0 ||
		sb->s_inode_table_block_start == 0 || sb->s_data_blocks_start == 0)
	{
		return NULL;
	}

	struct hfs_state *state = malloc(sizeof(struct hfs_state));
	if (!state)
	{
		return NULL;
	}
	state->dev = dev;
	memcpy(&state->sb, sb, sizeof(struct superblock));

	state->block_bitmap = malloc(FLAGS_PER_BLOCK * sizeof(uint32_t));
	state->inode_bitmap = malloc(FLAGS_PER_BLOCK * sizeof(uint32_t));
	if (!state->block_bitmap || !state->inode_bitmap)
	{
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}

	if (blkread(dev, state->sb.s_block_bitmap, &blk) != 0)
	{
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}
	memcpy(state->block_bitmap, blk.bitmap,
		   FLAGS_PER_BLOCK * sizeof(uint32_t));

	if (blkread(dev, state->sb.s_inode_bitmap, &blk) != 0)
	{
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}
	memcpy(state->inode_bitmap, blk.bitmap,
		   FLAGS_PER_BLOCK * sizeof(uint32_t));

	// setup vfs structure
	vfs *fsys = malloc(sizeof(vfs));
	if (!fsys)
	{
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}

	fsys->type = &hfs_fs_type;
	fsys->vcovered = NULL;
	fsys->fs_data = state;

	vnode *root = malloc(sizeof(vnode));
	if (!root)
	{
		free(fsys);
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}

	struct inode root_inode;
	if (read_inode(state, 0, &root_inode) != 0)
	{
		free(root);
		free(fsys);
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}

	struct inode_info *info = malloc(sizeof(struct inode_info));
	if (!info)
	{
		free(root);
		free(fsys);
		free(state->block_bitmap);
		free(state->inode_bitmap);
		free(state);
		return NULL;
	}
	info->inode_number = 0;
	memcpy(&info->inode, &root_inode, sizeof(struct inode));

	memset(root, 0, sizeof(vnode));
	strncpy(root->name, "/", sizeof(root->name));
	root->vfs_ptr = fsys;
	root->type = V_DIRECTORY;
	root->ops = &hfs_vnode_ops;
	root->flags = 0;
	root->data = info;
	root->vfs_mountedhere = NULL;

	fsys->vroot = root;

	return fsys;
}

// Unmount filesystem
int32_t hfs_unmount(vfs *fsys)
{

	if (!fsys || !fsys->fs_data)
	{
		return -1;
	}

	struct hfs_state *state = (struct hfs_state *)fsys->fs_data;
	union block blk;

	// flush bitmaps
	if (state->block_bitmap)
	{
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->block_bitmap,
			   FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
	}
	if (state->inode_bitmap)
	{
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->inode_bitmap,
			   FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);
	}

	if (fsys->vroot)
	{
		if (fsys->vroot->data)
		{
			free(fsys->vroot->data);
		}
		free(fsys->vroot);
	}

	free(state->block_bitmap);
	free(state->inode_bitmap);
	free(state);
	free(fsys);

	return 0;
}

// Create file
int32_t hfs_create(vnode *root, const char *path)
{

	if (!root || !path)
	{
		return -1;
	}
	refresh_state((struct hfs_state *)root->vfs_ptr->fs_data);
	if (strcmp(path, "/") == 0)
	{
		return -1;
	}

	struct hfs_state *state = (struct hfs_state *)root->vfs_ptr->fs_data;
	char temp[256];
	strncpy(temp, path, sizeof(temp));
	temp[sizeof(temp) - 1] = '\0';

	char *save = NULL;
	char *token = strtok_r(temp, "/", &save);
	if (!token)
		return -1;

	uint32_t parent_inode_num = 0;
	struct inode parent_inode;
	if (read_inode(state, 0, &parent_inode) != 0)
	{
		return -1;
	}

	int depth = 0;
	char *next = strtok_r(NULL, "/", &save);
	while (next)
	{
		depth++;
		if (depth > DIRECTORY_DEPTH_LIMIT)
			return -1;

		uint32_t child_num = 0;
		struct inode child_inode;
		if (directory_lookup(state, &parent_inode, token,
							 &child_num, &child_inode) != 0)
		{
			return -1;
		}
		if (!child_inode.i_is_directory)
		{
			return -1;
		}

		parent_inode = child_inode;
		parent_inode_num = child_num;
		token = next;
		next = strtok_r(NULL, "/", &save);
	}

	char child_name[DIRECTORY_NAME_SIZE];
	memset(child_name, 0, sizeof(child_name));
	strncpy(child_name, token, DIRECTORY_NAME_SIZE - 1);

	uint32_t existing;
	struct inode tmp;
	if (directory_lookup(state, &parent_inode, child_name, &existing, &tmp) == 0)
	{
		return -1;
	}

	int32_t new_inode_num = -1;
	for (uint32_t i = 0; i < state->sb.s_inodes_count; i++)
	{
		if ((state->inode_bitmap[i / 32] & (1 << (i % 32))) == 0)
		{
			new_inode_num = (int32_t)i;
			break;
		}
	}
	if (new_inode_num < 0)
	{
		return -1;
	}
	state->inode_bitmap[new_inode_num / 32] |= (1 << (new_inode_num % 32));

	union block blk;
	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
	if (blkwrite(state->dev, state->sb.s_inode_bitmap, &blk) != 0)
	{
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		return -1;
	}

	struct inode new_inode;
	memset(&new_inode, 0, sizeof(struct inode));
	new_inode.i_is_directory = 0;
	new_inode.i_size = 0;

	if (write_inode(state, (uint32_t)new_inode_num, &new_inode) != 0)
	{
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);
		return -1;
	}

	int added = 0;
	for (uint32_t i = 0; i < INODE_DIRECT_POINTERS && !added; i++)
	{
		if (parent_inode.i_direct_pointers[i] == 0)
			continue;

		if (blkread(state->dev, parent_inode.i_direct_pointers[i], &blk) != 0)
		{
			return -1;
		}
		for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK && !added; j++)
		{
			struct directory_entry *ent = &blk.directory_block.entries[j];
			if (ent->inode_number == 0)
			{
				ent->inode_number = (uint32_t)new_inode_num;
				memset(ent->name, 0, DIRECTORY_NAME_SIZE);
				strncpy(ent->name, child_name, DIRECTORY_NAME_SIZE - 1);
				if (blkwrite(state->dev, parent_inode.i_direct_pointers[i], &blk) != 0)
				{
					return -1;
				}
				uint32_t pos = i * DIRECTORY_ENTRIES_PER_BLOCK + j + 1;
				uint32_t need = pos * DIRECTORY_ENTRY_SIZE;
				if (parent_inode.i_size < need)
				{
					parent_inode.i_size = need;
					write_inode(state, parent_inode_num, &parent_inode);
				}
				added = 1;
			}
		}
	}

	if (!added)
	{
		int slot = -1;
		for (int i = 0; i < INODE_DIRECT_POINTERS; i++)
		{
			if (parent_inode.i_direct_pointers[i] == 0)
			{
				slot = i;
				break;
			}
		}

		if (slot >= 0)
		{
			int32_t blk_idx = -1;
			for (uint32_t i = state->sb.s_data_blocks_start;
				 i < state->sb.s_blocks_count; i++)
			{
				if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
				{
					blk_idx = (int32_t)i;
					break;
				}
			}
			if (blk_idx < 0)
			{
				return -1;
			}
			state->block_bitmap[blk_idx / 32] |= (1 << (blk_idx % 32));
			memset(&blk, 0, sizeof(blk));
			memcpy(blk.bitmap, state->block_bitmap,
				   FLAGS_PER_BLOCK * sizeof(uint32_t));
			if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
			{
				state->block_bitmap[blk_idx / 32] &=
					~(1 << (blk_idx % 32));
				return -1;
			}

			memset(&blk, 0, sizeof(blk));
			blk.directory_block.entries[0].inode_number = (uint32_t)new_inode_num;
			memset(blk.directory_block.entries[0].name, 0, DIRECTORY_NAME_SIZE);
			strncpy(blk.directory_block.entries[0].name, child_name,
					DIRECTORY_NAME_SIZE - 1);
			if (blkwrite(state->dev, (uint32_t)blk_idx, &blk) != 0)
			{
				state->block_bitmap[blk_idx / 32] &=
					~(1 << (blk_idx % 32));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
				return -1;
			}

			parent_inode.i_direct_pointers[slot] = (uint32_t)blk_idx;
			parent_inode.i_size = (slot * DIRECTORY_ENTRIES_PER_BLOCK + 1) * DIRECTORY_ENTRY_SIZE;
			write_inode(state, parent_inode_num, &parent_inode);
			added = 1;
		}
	}

	if (!added)
	{
		union block ptrblk;
		memset(&ptrblk, 0, sizeof(ptrblk));
		if (parent_inode.i_single_indirect_pointer)
		{
			if (blkread(state->dev, parent_inode.i_single_indirect_pointer, &ptrblk) != 0)
			{
				return -1;
			}
		}

		int pointer_slot = -1;
		for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK && pointer_slot < 0; p++)
		{
			if (ptrblk.pointers[p] == 0)
			{
				pointer_slot = p;
			}
		}

		int32_t data_block = -1;
		if (pointer_slot < 0)
		{
			for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK && data_block < 0; p++)
			{
				if (ptrblk.pointers[p] == 0)
					continue;
				if (blkread(state->dev, ptrblk.pointers[p], &blk) != 0)
				{
					return -1;
				}
				for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
				{
					struct directory_entry *ent = &blk.directory_block.entries[j];
					if (ent->inode_number == 0)
					{
						ent->inode_number = (uint32_t)new_inode_num;
						memset(ent->name, 0, DIRECTORY_NAME_SIZE);
						strncpy(ent->name, child_name, DIRECTORY_NAME_SIZE - 1);
						if (blkwrite(state->dev, ptrblk.pointers[p], &blk) != 0)
						{
							return -1;
						}
						parent_inode.i_size += DIRECTORY_ENTRY_SIZE;
						write_inode(state, parent_inode_num, &parent_inode);
						added = 1;
						break;
					}
				}
			}
			if (added)
			{
				return 0;
			}
		}

		if (!added)
		{
			for (uint32_t i = state->sb.s_data_blocks_start;
				 i < state->sb.s_blocks_count && data_block < 0; i++)
			{
				if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
				{
					data_block = (int32_t)i;
					state->block_bitmap[i / 32] |= (1 << (i % 32));
				}
			}
			if (data_block < 0)
			{
				return -1;
			}

			memset(&blk, 0, sizeof(blk));
			memcpy(blk.bitmap, state->block_bitmap,
				   FLAGS_PER_BLOCK * sizeof(uint32_t));
			if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
			{
				state->block_bitmap[data_block / 32] &=
					~(1 << (data_block % 32));
				return -1;
			}

			memset(&blk, 0, sizeof(blk));
			blk.directory_block.entries[0].inode_number = (uint32_t)new_inode_num;
			memset(blk.directory_block.entries[0].name, 0, DIRECTORY_NAME_SIZE);
			strncpy(blk.directory_block.entries[0].name, child_name,
					DIRECTORY_NAME_SIZE - 1);
			if (blkwrite(state->dev, (uint32_t)data_block, &blk) != 0)
			{
				state->block_bitmap[data_block / 32] &=
					~(1 << (data_block % 32));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
				return -1;
			}

			if (pointer_slot < 0)
			{
				for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK; p++)
				{
					if (ptrblk.pointers[p] == 0)
					{
						pointer_slot = p;
						break;
					}
				}
			}

			if (parent_inode.i_single_indirect_pointer == 0)
			{
				int32_t ptr_block = -1;
				for (uint32_t i = state->sb.s_data_blocks_start;
					 i < state->sb.s_blocks_count; i++)
				{
					if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
					{
						ptr_block = (int32_t)i;
						state->block_bitmap[i / 32] |= (1 << (i % 32));
						break;
					}
				}
				if (ptr_block < 0)
				{
					return -1;
				}
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
				{
					state->block_bitmap[ptr_block / 32] &=
						~(1 << (ptr_block % 32));
					return -1;
				}
				parent_inode.i_single_indirect_pointer = (uint32_t)ptr_block;
				memset(&ptrblk, 0, sizeof(ptrblk));
			}

			ptrblk.pointers[pointer_slot < 0 ? 0 : pointer_slot] = (uint16_t)data_block;
			if (blkwrite(state->dev, parent_inode.i_single_indirect_pointer, &ptrblk) != 0)
			{
				return -1;
			}
			parent_inode.i_size += DIRECTORY_ENTRY_SIZE;
			write_inode(state, parent_inode_num, &parent_inode);
			added = 1;
		}
	}

	return added ? 0 : -1;
}

// Make directory
int32_t hfs_mkdir(vnode *root, const char *path)
{

	if (!root || !path)
	{
		return -1;
	}
	refresh_state((struct hfs_state *)root->vfs_ptr->fs_data);
	if (strcmp(path, "/") == 0)
	{
		return -1;
	}

	struct hfs_state *state = (struct hfs_state *)root->vfs_ptr->fs_data;
	char temp[256];
	strncpy(temp, path, sizeof(temp));
	temp[sizeof(temp) - 1] = '\0';

	char *save = NULL;
	char *token = strtok_r(temp, "/", &save);
	if (!token)
	{
		return -1;
	}

	uint32_t parent_inode_num = 0;
	struct inode parent_inode;
	if (read_inode(state, 0, &parent_inode) != 0)
	{
		return -1;
	}

	int depth = 0;
	char *next = strtok_r(NULL, "/", &save);
	while (next)
	{
		depth++;
		if (depth > DIRECTORY_DEPTH_LIMIT)
			return -1;

		uint32_t child_num = 0;
		struct inode child_inode;
		if (directory_lookup(state, &parent_inode, token,
							 &child_num, &child_inode) != 0)
		{
			return -1;
		}
		if (!child_inode.i_is_directory)
		{
			return -1;
		}

		parent_inode = child_inode;
		parent_inode_num = child_num;
		token = next;
		next = strtok_r(NULL, "/", &save);
	}

	char child_name[DIRECTORY_NAME_SIZE];
	memset(child_name, 0, sizeof(child_name));
	strncpy(child_name, token, DIRECTORY_NAME_SIZE - 1);

	uint32_t existing;
	struct inode tmp;
	if (directory_lookup(state, &parent_inode, child_name, &existing, &tmp) == 0)
	{
		return -1;
	}

	int32_t new_inode_num = -1;
	for (uint32_t i = 0; i < state->sb.s_inodes_count; i++)
	{
		if ((state->inode_bitmap[i / 32] & (1 << (i % 32))) == 0)
		{
			new_inode_num = (int32_t)i;
			break;
		}
	}
	if (new_inode_num < 0)
	{
		return -1;
	}
	state->inode_bitmap[new_inode_num / 32] |= (1 << (new_inode_num % 32));

	union block blk;
	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
	if (blkwrite(state->dev, state->sb.s_inode_bitmap, &blk) != 0)
	{
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		return -1;
	}

	struct inode new_inode;
	memset(&new_inode, 0, sizeof(struct inode));
	new_inode.i_is_directory = 1;
	new_inode.i_size = 0;

	// allocate data block for directory
	int32_t dir_block = -1;
	for (uint32_t i = state->sb.s_data_blocks_start;
		 i < state->sb.s_blocks_count; i++)
	{
		if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
		{
			dir_block = (int32_t)i;
			break;
		}
	}
	if (dir_block < 0)
	{
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);
		return -1;
	}
	state->block_bitmap[dir_block / 32] |= (1 << (dir_block % 32));
	memset(&blk, 0, sizeof(blk));
	memcpy(blk.bitmap, state->block_bitmap,
		   FLAGS_PER_BLOCK * sizeof(uint32_t));
	if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
	{
		state->block_bitmap[dir_block / 32] &=
			~(1 << (dir_block % 32));
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);
		return -1;
	}
	new_inode.i_direct_pointers[0] = (uint32_t)dir_block;

	memset(&blk, 0, sizeof(blk));
	if (blkwrite(state->dev, (uint32_t)dir_block, &blk) != 0)
	{
		state->block_bitmap[dir_block / 32] &=
			~(1 << (dir_block % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->block_bitmap,
			   FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);
		return -1;
	}

	if (write_inode(state, (uint32_t)new_inode_num, &new_inode) != 0)
	{
		state->block_bitmap[dir_block / 32] &=
			~(1 << (dir_block % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->block_bitmap,
			   FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
		state->inode_bitmap[new_inode_num / 32] &=
			~(1 << (new_inode_num % 32));
		memset(&blk, 0, sizeof(blk));
		memcpy(blk.bitmap, state->inode_bitmap, FLAGS_PER_BLOCK * sizeof(uint32_t));
		blkwrite(state->dev, state->sb.s_inode_bitmap, &blk);
		return -1;
	}

	int added = 0;
	for (uint32_t i = 0; i < INODE_DIRECT_POINTERS && !added; i++)
	{
		if (parent_inode.i_direct_pointers[i] == 0)
			continue;

		if (blkread(state->dev, parent_inode.i_direct_pointers[i], &blk) != 0)
		{
			return -1;
		}
		for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK && !added; j++)
		{
			struct directory_entry *ent = &blk.directory_block.entries[j];
			if (ent->inode_number == 0)
			{
				ent->inode_number = (uint32_t)new_inode_num;
				memset(ent->name, 0, DIRECTORY_NAME_SIZE);
				strncpy(ent->name, child_name, DIRECTORY_NAME_SIZE - 1);
				if (blkwrite(state->dev, parent_inode.i_direct_pointers[i], &blk) != 0)
				{
					return -1;
				}
				uint32_t pos = i * DIRECTORY_ENTRIES_PER_BLOCK + j + 1;
				uint32_t need = pos * DIRECTORY_ENTRY_SIZE;
				if (parent_inode.i_size < need)
				{
					parent_inode.i_size = need;
					write_inode(state, parent_inode_num, &parent_inode);
				}
				added = 1;
			}
		}
	}

	if (!added)
	{
		int slot = -1;
		for (int i = 0; i < INODE_DIRECT_POINTERS; i++)
		{
			if (parent_inode.i_direct_pointers[i] == 0)
			{
				slot = i;
				break;
			}
		}

		if (slot >= 0)
		{
			int32_t blk_idx = -1;
			for (uint32_t i = state->sb.s_data_blocks_start;
				 i < state->sb.s_blocks_count; i++)
			{
				if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
				{
					blk_idx = (int32_t)i;
					break;
				}
			}
			if (blk_idx < 0)
			{
				return -1;
			}
			state->block_bitmap[blk_idx / 32] |= (1 << (blk_idx % 32));
			memset(&blk, 0, sizeof(blk));
			memcpy(blk.bitmap, state->block_bitmap,
				   FLAGS_PER_BLOCK * sizeof(uint32_t));
			if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
			{
				state->block_bitmap[blk_idx / 32] &=
					~(1 << (blk_idx % 32));
				return -1;
			}

			memset(&blk, 0, sizeof(blk));
			blk.directory_block.entries[0].inode_number = (uint32_t)new_inode_num;
			memset(blk.directory_block.entries[0].name, 0, DIRECTORY_NAME_SIZE);
			strncpy(blk.directory_block.entries[0].name, child_name,
					DIRECTORY_NAME_SIZE - 1);
			if (blkwrite(state->dev, (uint32_t)blk_idx, &blk) != 0)
			{
				state->block_bitmap[blk_idx / 32] &=
					~(1 << (blk_idx % 32));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
				return -1;
			}

			parent_inode.i_direct_pointers[slot] = (uint32_t)blk_idx;
			parent_inode.i_size = (slot * DIRECTORY_ENTRIES_PER_BLOCK + 1) * DIRECTORY_ENTRY_SIZE;
			write_inode(state, parent_inode_num, &parent_inode);
			added = 1;
		}
	}

	if (!added)
	{
		union block ptrblk;
		memset(&ptrblk, 0, sizeof(ptrblk));
		if (parent_inode.i_single_indirect_pointer)
		{
			if (blkread(state->dev, parent_inode.i_single_indirect_pointer, &ptrblk) != 0)
			{
				return -1;
			}
		}

		int pointer_slot = -1;
		for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK && pointer_slot < 0; p++)
		{
			if (ptrblk.pointers[p] == 0)
			{
				pointer_slot = p;
			}
		}

		int32_t data_block = -1;
		if (pointer_slot < 0)
		{
			for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK && data_block < 0; p++)
			{
				if (ptrblk.pointers[p] == 0)
					continue;
				if (blkread(state->dev, ptrblk.pointers[p], &blk) != 0)
				{
					return -1;
				}
				for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
				{
					struct directory_entry *ent = &blk.directory_block.entries[j];
					if (ent->inode_number == 0)
					{
						ent->inode_number = (uint32_t)new_inode_num;
						memset(ent->name, 0, DIRECTORY_NAME_SIZE);
						strncpy(ent->name, child_name, DIRECTORY_NAME_SIZE - 1);
						if (blkwrite(state->dev, ptrblk.pointers[p], &blk) != 0)
						{
							return -1;
						}
						parent_inode.i_size += DIRECTORY_ENTRY_SIZE;
						write_inode(state, parent_inode_num, &parent_inode);
						added = 1;
						break;
					}
				}
			}
			if (added)
				return 0;
		}

		if (!added)
		{
			for (uint32_t i = state->sb.s_data_blocks_start;
				 i < state->sb.s_blocks_count && data_block < 0; i++)
			{
				if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
				{
					data_block = (int32_t)i;
					state->block_bitmap[i / 32] |= (1 << (i % 32));
				}
			}
			if (data_block < 0)
			{
				return -1;
			}

			memset(&blk, 0, sizeof(blk));
			memcpy(blk.bitmap, state->block_bitmap,
				   FLAGS_PER_BLOCK * sizeof(uint32_t));
			if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
			{
				state->block_bitmap[data_block / 32] &=
					~(1 << (data_block % 32));
				return -1;
			}

			memset(&blk, 0, sizeof(blk));
			blk.directory_block.entries[0].inode_number = (uint32_t)new_inode_num;
			memset(blk.directory_block.entries[0].name, 0, DIRECTORY_NAME_SIZE);
			strncpy(blk.directory_block.entries[0].name, child_name,
					DIRECTORY_NAME_SIZE - 1);
			if (blkwrite(state->dev, (uint32_t)data_block, &blk) != 0)
			{
				state->block_bitmap[data_block / 32] &=
					~(1 << (data_block % 32));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				blkwrite(state->dev, state->sb.s_block_bitmap, &blk);
				return -1;
			}

			if (pointer_slot < 0)
			{
				for (uint32_t p = 0; p < INODE_INDIRECT_POINTERS_PER_BLOCK; p++)
				{
					if (ptrblk.pointers[p] == 0)
					{
						pointer_slot = p;
						break;
					}
				}
			}

			if (parent_inode.i_single_indirect_pointer == 0)
			{
				int32_t ptr_block = -1;
				for (uint32_t i = state->sb.s_data_blocks_start;
					 i < state->sb.s_blocks_count; i++)
				{
					if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
					{
						ptr_block = (int32_t)i;
						state->block_bitmap[i / 32] |= (1 << (i % 32));
						break;
					}
				}
				if (ptr_block < 0)
				{
					return -1;
				}
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
				{
					state->block_bitmap[ptr_block / 32] &=
						~(1 << (ptr_block % 32));
					return -1;
				}
				parent_inode.i_single_indirect_pointer = (uint32_t)ptr_block;
				memset(&ptrblk, 0, sizeof(ptrblk));
			}

			ptrblk.pointers[pointer_slot < 0 ? 0 : pointer_slot] = (uint16_t)data_block;
			if (blkwrite(state->dev, parent_inode.i_single_indirect_pointer, &ptrblk) != 0)
			{
				return -1;
			}
			parent_inode.i_size += DIRECTORY_ENTRY_SIZE;
			write_inode(state, parent_inode_num, &parent_inode);
			added = 1;
		}
	}

	return added ? 0 : -1;
}

// Remove file or directory
int32_t hfs_remove(vnode *root, const char *path)
{

	if (!root || !path)
	{
		return -1;
	}
	refresh_state((struct hfs_state *)root->vfs_ptr->fs_data);
	if (strcmp(path, "/") == 0)
	{
		return -1;
	}

	struct hfs_state *state = (struct hfs_state *)root->vfs_ptr->fs_data;
	char temp[256];
	strncpy(temp, path, sizeof(temp));
	temp[sizeof(temp) - 1] = '\0';

	char *save = NULL;
	char *token = strtok_r(temp, "/", &save);
	if (!token)
	{
		return -1;
	}

	uint32_t parent_inode_num = 0;
	struct inode parent_inode;
	if (read_inode(state, 0, &parent_inode) != 0)
	{
		return -1;
	}

	int depth = 0;
	char *next = strtok_r(NULL, "/", &save);
	while (next)
	{
		depth++;
		if (depth > DIRECTORY_DEPTH_LIMIT)
			return -1;

		uint32_t child_num = 0;
		struct inode child_inode;
		if (directory_lookup(state, &parent_inode, token,
							 &child_num, &child_inode) != 0)
		{
			return -1;
		}
		if (!child_inode.i_is_directory)
		{
			return -1;
		}

		parent_inode = child_inode;
		parent_inode_num = child_num;
		token = next;
		next = strtok_r(NULL, "/", &save);
	}

	char child_name[DIRECTORY_NAME_SIZE];
	memset(child_name, 0, sizeof(child_name));
	strncpy(child_name, token, DIRECTORY_NAME_SIZE - 1);

	uint32_t target_inode_num;
	struct inode target_inode;
	if (directory_lookup(state, &parent_inode, child_name,
						 &target_inode_num, &target_inode) != 0)
	{
		return -1;
	}

	if (clear_dir_tree(state, target_inode_num, &target_inode) != 0)
	{
		return -1;
	}

	union block blk;
	for (uint32_t i = 0; i < INODE_DIRECT_POINTERS; i++)
	{
		if (parent_inode.i_direct_pointers[i] == 0)
			continue;
		if (blkread(state->dev, parent_inode.i_direct_pointers[i], &blk) != 0)
		{
			return -1;
		}
		for (uint32_t j = 0; j < DIRECTORY_ENTRIES_PER_BLOCK; j++)
		{
			struct directory_entry *ent = &blk.directory_block.entries[j];
			if (ent->inode_number != 0 &&
				strncmp(ent->name, child_name, DIRECTORY_NAME_SIZE) == 0)
			{
				ent->inode_number = 0;
				ent->name[0] = '\0';
				if (blkwrite(state->dev, parent_inode.i_direct_pointers[i], &blk) != 0)
				{
					return -1;
				}
				if (parent_inode.i_size >= DIRECTORY_ENTRY_SIZE)
				{
					parent_inode.i_size -= DIRECTORY_ENTRY_SIZE;
					write_inode(state, parent_inode_num, &parent_inode);
				}
				return 0;
			}
		}
	}

	return 0;
}

// Open vnode
vnode *hfs_open(vnode *node, const char *path, uint32_t flags)
{

	if (!node || !path)
	{
		return NULL;
	}
	refresh_state((struct hfs_state *)node->vfs_ptr->fs_data);

	struct hfs_state *state = (struct hfs_state *)node->vfs_ptr->fs_data;
	uint32_t inode_num = 0;
	struct inode in;

	if (strcmp(path, "/") == 0)
	{
		if (read_inode(state, 0, &in) != 0)
		{
			return NULL;
		}
	}
	else
	{
		char temp[256];
		strncpy(temp, path, sizeof(temp));
		temp[sizeof(temp) - 1] = '\0';

		char *save = NULL;
		char *token = strtok_r(temp, "/", &save);
		if (!token)
			return NULL;

		if (read_inode(state, 0, &in) != 0)
		{
			return NULL;
		}
		int depth = 0;
		while (token)
		{
			depth++;
			if (depth > DIRECTORY_DEPTH_LIMIT)
				return NULL;

			uint32_t next_num = 0;
			struct inode next_inode;
			if (directory_lookup(state, &in, token, &next_num, &next_inode) != 0)
			{
				return NULL;
			}
			in = next_inode;
			inode_num = next_num;
			token = strtok_r(NULL, "/", &save);
		}
	}

	vnode *new_node = malloc(sizeof(vnode));
	if (!new_node)
	{
		return NULL;
	}
	memset(new_node, 0, sizeof(vnode));

	const char *last_comp = path;
	for (const char *p = path; *p; p++)
	{
		if (*p == '/')
		{
			last_comp = p + 1;
		}
	}
	strncpy(new_node->name, last_comp, sizeof(new_node->name));
	new_node->name[sizeof(new_node->name) - 1] = '\0';

	new_node->vfs_ptr = node->vfs_ptr;
	new_node->type = in.i_is_directory ? V_DIRECTORY : V_FILE;
	new_node->ops = &hfs_vnode_ops;
	new_node->flags = flags;
	new_node->vfs_mountedhere = NULL;

	struct inode_info *info = malloc(sizeof(struct inode_info));
	if (!info)
	{
		free(new_node);
		return NULL;
	}
	info->inode_number = inode_num;
	memcpy(&info->inode, &in, sizeof(struct inode));
	new_node->data = info;

	return new_node;
}

int32_t hfs_close(vnode *node)
{

	if (!node)
	{
		return -1;
	}

	if (node->data)
	{
		free(node->data);
		node->data = NULL;
	}

	free(node);
	return 0;
}

int32_t hfs_read(vnode *node, uint32_t offs, uint32_t size, void *buf)
{

	if (!node || !node->data || !buf || size == 0)
	{
		return -1;
	}
	refresh_state((struct hfs_state *)node->vfs_ptr->fs_data);

	struct inode_info *info = (struct inode_info *)node->data;
	struct hfs_state *state = (struct hfs_state *)node->vfs_ptr->fs_data;

	// refresh inode
	read_inode(state, info->inode_number, &info->inode);

	struct inode in = info->inode;
	if (in.i_is_directory)
	{
		return -1;
	}

	if (offs >= in.i_size)
	{
		return 0;
	}

	uint32_t to_read = size;
	if (offs + to_read > in.i_size)
	{
		to_read = in.i_size - offs;
	}

	uint32_t bytes_read = 0;
	union block blk;

	while (bytes_read < to_read)
	{

		uint32_t current_offset = offs + bytes_read;
		uint32_t block_idx = current_offset / BLOCK_SIZE;
		uint32_t block_off = current_offset % BLOCK_SIZE;

		uint32_t lba = 0;
		if (block_idx < INODE_DIRECT_POINTERS)
		{
			lba = in.i_direct_pointers[block_idx];
		}
		else
		{
			uint32_t indirect_index = block_idx - INODE_DIRECT_POINTERS;
			if (in.i_single_indirect_pointer && indirect_index < INODE_INDIRECT_POINTERS_PER_BLOCK)
			{
				union block ptrblk;
				if (blkread(state->dev, in.i_single_indirect_pointer, &ptrblk) != 0)
				{
					return -1;
				}
				lba = ptrblk.pointers[indirect_index];
			}
		}
		if (lba == 0)
		{
			break;
		}

		if (blkread(state->dev, lba, &blk) != 0)
		{
			return -1;
		}

		uint32_t chunk = BLOCK_SIZE - block_off;
		if (chunk > (to_read - bytes_read))
		{
			chunk = to_read - bytes_read;
		}

		memcpy((uint8_t *)buf + bytes_read, blk.data + block_off, chunk);
		bytes_read += chunk;
	}

	return bytes_read;
}

int32_t hfs_write(vnode *node, uint32_t offs, uint32_t size, void *buf)
{

	if (!node || !node->data || !buf || size == 0)
	{
		return -1;
	}
	refresh_state((struct hfs_state *)node->vfs_ptr->fs_data);

	struct inode_info *info = (struct inode_info *)node->data;
	struct hfs_state *state = (struct hfs_state *)node->vfs_ptr->fs_data;

	// refresh inode
	read_inode(state, info->inode_number, &info->inode);
	struct inode in = info->inode;
	if (in.i_is_directory)
	{
		return -1;
	}

	uint32_t bytes_written = 0;
	union block blk;

	while (bytes_written < size)
	{

		uint32_t current_offset = offs + bytes_written;
		uint32_t block_idx = current_offset / BLOCK_SIZE;
		uint32_t block_off = current_offset % BLOCK_SIZE;

		bool new_block = false;
		uint32_t lba = 0;

		if (block_idx < INODE_DIRECT_POINTERS)
		{
			if (in.i_direct_pointers[block_idx] == 0)
			{
				int32_t blk_idx = -1;
				for (uint32_t i = state->sb.s_data_blocks_start;
					 i < state->sb.s_blocks_count; i++)
				{
					if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
					{
						blk_idx = (int32_t)i;
						break;
					}
				}
				if (blk_idx < 0)
					return -1;
				state->block_bitmap[blk_idx / 32] |= (1 << (blk_idx % 32));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
				{
					state->block_bitmap[blk_idx / 32] &=
						~(1 << (blk_idx % 32));
					return -1;
				}
				in.i_direct_pointers[block_idx] = (uint32_t)blk_idx;
				new_block = true;
			}
			lba = in.i_direct_pointers[block_idx];
		}
		else
		{
			uint32_t indirect_index = block_idx - INODE_DIRECT_POINTERS;
			if (indirect_index >= INODE_INDIRECT_POINTERS_PER_BLOCK)
				return -1;

			union block ptrblk;
			if (in.i_single_indirect_pointer == 0)
			{
				int32_t ptr_block = -1;
				for (uint32_t i = state->sb.s_data_blocks_start;
					 i < state->sb.s_blocks_count; i++)
				{
					if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
					{
						ptr_block = (int32_t)i;
						break;
					}
				}
				if (ptr_block < 0)
					return -1;
				state->block_bitmap[ptr_block / 32] |= (1 << (ptr_block % 32));
				memset(&ptrblk, 0, sizeof(ptrblk));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
				{
					state->block_bitmap[ptr_block / 32] &=
						~(1 << (ptr_block % 32));
					return -1;
				}
				if (blkwrite(state->dev, (uint32_t)ptr_block, &ptrblk) != 0)
				{
					return -1;
				}
				in.i_single_indirect_pointer = (uint32_t)ptr_block;
			}

			if (blkread(state->dev, in.i_single_indirect_pointer, &ptrblk) != 0)
			{
				return -1;
			}
			if (ptrblk.pointers[indirect_index] == 0)
			{
				int32_t blk_idx = -1;
				for (uint32_t i = state->sb.s_data_blocks_start;
					 i < state->sb.s_blocks_count; i++)
				{
					if ((state->block_bitmap[i / 32] & (1 << (i % 32))) == 0)
					{
						blk_idx = (int32_t)i;
						break;
					}
				}
				if (blk_idx < 0)
					return -1;
				state->block_bitmap[blk_idx / 32] |= (1 << (blk_idx % 32));
				memset(&blk, 0, sizeof(blk));
				memcpy(blk.bitmap, state->block_bitmap,
					   FLAGS_PER_BLOCK * sizeof(uint32_t));
				if (blkwrite(state->dev, state->sb.s_block_bitmap, &blk) != 0)
				{
					state->block_bitmap[blk_idx / 32] &=
						~(1 << (blk_idx % 32));
					return -1;
				}
				ptrblk.pointers[indirect_index] = (uint16_t)blk_idx;
				if (blkwrite(state->dev, in.i_single_indirect_pointer, &ptrblk) != 0)
				{
					return -1;
				}
				new_block = true;
			}
			lba = ptrblk.pointers[indirect_index];
		}

		uint32_t chunk = BLOCK_SIZE - block_off;
		if (chunk > (size - bytes_written))
		{
			chunk = size - bytes_written;
		}

		if (chunk == BLOCK_SIZE && block_off == 0 && !new_block)
		{
			memcpy(blk.data, (uint8_t *)buf + bytes_written, chunk);
			if (blkwrite(state->dev, lba, blk.data) != 0)
			{
				return -1;
			}
		}
		else
		{
			if (new_block)
			{
				memset(&blk, 0, sizeof(blk));
			}
			else
			{
				if (blkread(state->dev, lba, &blk) != 0)
				{
					return -1;
				}
			}
			memcpy(blk.data + block_off, (uint8_t *)buf + bytes_written, chunk);
			if (blkwrite(state->dev, lba, &blk) != 0)
			{
				return -1;
			}
		}

		bytes_written += chunk;
	}

	uint32_t new_size = offs + bytes_written;
	if (new_size > in.i_size)
	{
		in.i_size = new_size;
	}

	if (write_inode(state, info->inode_number, &in) != 0)
	{
		return -1;
	}
	memcpy(&info->inode, &in, sizeof(struct inode));

	return bytes_written;
}
